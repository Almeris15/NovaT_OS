/* NovaT S2 extent allocator. See <fs/btrfs_alloc.h> for the on-disk layout. */

#include <fs/btrfs_alloc.h>
#include <fs/btrfs.h>
#include <drivers/block.h>
#include <drivers/block_cache.h>
#include <drivers/serial.h>
#include <lib/string.h>
#include <crypto.h>

#define DEVICE_SECTOR 512u
#define ALLOC_BLOCK   BTRFS_ALLOC_STATE_SIZE

typedef struct {
    uint64_t start;
    uint32_t blocks;
    uint8_t is_data;
} alloc_range_t;

static btrfs_alloc_state_t alloc_state;
static btrfs_alloc_state_t alloc_snapshot;
static btrfs_alloc_state_t alloc_plan_state;
static alloc_range_t alloc_plan_deferred[BTRFS_ALLOC_MAX_RANGES];
static alloc_range_t alloc_plan_txn_alloc[BTRFS_ALLOC_TXN_MAX];
static alloc_range_t alloc_plan_txn_free[BTRFS_ALLOC_TXN_MAX];
static uint32_t alloc_plan_deferred_count;
static uint32_t alloc_plan_txn_alloc_count;
static uint32_t alloc_plan_txn_free_count;
static int alloc_plan_valid;
static alloc_range_t deferred[BTRFS_ALLOC_MAX_RANGES];
static uint32_t deferred_count;
static alloc_range_t txn_alloc[BTRFS_ALLOC_TXN_MAX];
static uint32_t txn_alloc_count;
static alloc_range_t txn_free[BTRFS_ALLOC_TXN_MAX];
static uint32_t txn_free_count;
static int alloc_ready;
static int alloc_in_txn;

static void state_checksum(btrfs_alloc_state_t* state) {
    memset(state->checksum, 0, sizeof(state->checksum));
    blake2b(state->checksum, sizeof(state->checksum), state, sizeof(*state));
}

static btrfs_chunk_map_t* alloc_chunk_map(void) {
    for (int i = 0; i < btrfs_fs.chunk_count; i++) {
        btrfs_chunk_map_t* map = &btrfs_fs.chunks[i];
        if (!map->used) continue;
        if (BTRFS_ALLOC_STATE_OFFSET >= map->logical &&
            BTRFS_ALLOC_STATE_OFFSET < map->logical + map->length) {
            return map;
        }
    }
    return NULL;
}

/* ------------------------------------------------------------------ */
/* Free-range bookkeeping                                              */
/* ------------------------------------------------------------------ */

static uint64_t range_start(const btrfs_alloc_state_t* state, uint32_t index) {
    return state->free[index * 2];
}

static uint32_t range_blocks(const btrfs_alloc_state_t* state, uint32_t index) {
    return (uint32_t)state->free[index * 2 + 1];
}

static void range_set(btrfs_alloc_state_t* state, uint32_t index,
                      uint64_t start, uint32_t blocks) {
    state->free[index * 2] = start;
    state->free[index * 2 + 1] = blocks;
}

static void range_remove(btrfs_alloc_state_t* state, uint32_t index) {
    uint32_t last = state->free_count - 1;
    if (index != last) range_set(state, index, range_start(state, last),
                                 range_blocks(state, last));
    state->free_count = last;
}

/* Insert one free range, merging it with an adjacent range on either side.
 * The allocator state block is never part of a free range: a free that covers
 * it is split around it. Returns -1 when the range list is full. */
static int range_add(btrfs_alloc_state_t* state, uint64_t start,
                     uint32_t blocks) {
    if (blocks == 0) return 0;
    uint64_t end = start + (uint64_t)blocks * ALLOC_BLOCK;

    if (start <= BTRFS_ALLOC_STATE_OFFSET && end > BTRFS_ALLOC_STATE_OFFSET) {
        uint64_t before = (BTRFS_ALLOC_STATE_OFFSET - start) / ALLOC_BLOCK;
        uint64_t after_start = BTRFS_ALLOC_STATE_OFFSET + ALLOC_BLOCK;
        uint64_t after = (end - after_start) / ALLOC_BLOCK;
        if (before > 0 && range_add(state, start, (uint32_t)before) != 0) {
            return -1;
        }
        if (after > 0 && range_add(state, after_start, (uint32_t)after) != 0) {
            return -1;
        }
        return 0;
    }

    int prev = -1;
    int next = -1;
    for (uint32_t i = 0; i < state->free_count; i++) {
        uint64_t other_start = range_start(state, i);
        uint64_t other_end =
            other_start + (uint64_t)range_blocks(state, i) * ALLOC_BLOCK;
        if (other_end == start) prev = (int)i;
        if (other_start == end) next = (int)i;
    }

    if (prev >= 0 && next >= 0) {
        uint32_t total = range_blocks(state, (uint32_t)prev) + blocks +
                         range_blocks(state, (uint32_t)next);
        range_set(state, (uint32_t)prev, range_start(state, (uint32_t)prev),
                  total);
        range_remove(state, (uint32_t)next);
        return 0;
    }
    if (prev >= 0) {
        uint32_t total = range_blocks(state, (uint32_t)prev) + blocks;
        range_set(state, (uint32_t)prev, range_start(state, (uint32_t)prev),
                  total);
        return 0;
    }
    if (next >= 0) {
        uint32_t total = blocks + range_blocks(state, (uint32_t)next);
        range_set(state, (uint32_t)next, start, total);
        return 0;
    }

    if (state->free_count >= BTRFS_ALLOC_MAX_RANGES) return -1;
    range_set(state, state->free_count, start, blocks);
    state->free_count++;
    return 0;
}

static int state_block_valid(const btrfs_alloc_state_t* state) {
    if (memcmp(state->magic, BTRFS_ALLOC_MAGIC, 8) != 0) return 0;
    if (state->version != BTRFS_ALLOC_VERSION) return 0;
    if (state->free_count > BTRFS_ALLOC_MAX_RANGES) return 0;

    btrfs_chunk_map_t* map = alloc_chunk_map();
    if (!map) return 0;
    if (state->chunk_logical != map->logical ||
        state->chunk_length != map->length) {
        return 0;
    }
    if (state->cursor < map->logical || state->cursor > map->logical + map->length) {
        return 0;
    }
    if (state->cursor < BTRFS_ALLOC_STATE_OFFSET + ALLOC_BLOCK) {
        return 0;
    }

    uint64_t chunk_end = map->logical + map->length;
    for (uint32_t i = 0; i < state->free_count; i++) {
        uint64_t start = range_start(state, i);
        uint32_t blocks = range_blocks(state, i);
        if (blocks == 0 ||
            (start % ALLOC_BLOCK) != 0 ||
            start < map->logical) {
            return 0;
        }
        uint64_t end = start + (uint64_t)blocks * ALLOC_BLOCK;
        if (end > chunk_end) return 0;
        if (start <= BTRFS_ALLOC_STATE_OFFSET &&
            end > BTRFS_ALLOC_STATE_OFFSET) {
            return 0;
        }
        for (uint32_t j = 0; j < i; j++) {
            uint64_t other_start = range_start(state, j);
            uint64_t other_end =
                other_start + (uint64_t)range_blocks(state, j) * ALLOC_BLOCK;
            if (start < other_end && other_start < end) return 0;
        }
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/* Transaction allocation/free log                                     */
/* ------------------------------------------------------------------ */

static void txn_reset(void) {
    txn_alloc_count = 0;
    txn_free_count = 0;
}

static int txn_record_alloc(uint64_t start, uint32_t blocks, int is_data) {
    if (txn_alloc_count >= BTRFS_ALLOC_TXN_MAX) {
        serial_puts("[btrfs] allocator: transaction allocation log is full\n");
        return -1;
    }
    txn_alloc[txn_alloc_count].start = start;
    txn_alloc[txn_alloc_count].blocks = blocks;
    txn_alloc[txn_alloc_count].is_data = (uint8_t)is_data;
    txn_alloc_count++;
    return 0;
}

static int txn_record_free(uint64_t start, uint32_t blocks) {
    if (blocks == 0) return 0;
    if (txn_free_count >= BTRFS_ALLOC_TXN_MAX) {
        serial_puts("[btrfs] allocator: transaction free log is full\n");
        return -1;
    }
    txn_free[txn_free_count].start = start;
    txn_free[txn_free_count].blocks = blocks;
    txn_free[txn_free_count].is_data = 0;
    txn_free_count++;
    return 0;
}

/* Sort and coalesce the requested frees. Called by the first reader, so the
 * extent-tree update sees one range per contiguous release. */
static void txn_coalesce_frees(void) {
    for (uint32_t i = 1; i < txn_free_count; i++) {
        alloc_range_t range = txn_free[i];
        uint32_t j = i;
        while (j > 0 && txn_free[j - 1].start > range.start) {
            txn_free[j] = txn_free[j - 1];
            j--;
        }
        txn_free[j] = range;
    }

    uint32_t out = 0;
    for (uint32_t i = 0; i < txn_free_count; i++) {
        uint64_t start = txn_free[i].start;
        uint64_t end = start + (uint64_t)txn_free[i].blocks * ALLOC_BLOCK;
        if (out > 0) {
            uint64_t prev_end = txn_free[out - 1].start +
                                (uint64_t)txn_free[out - 1].blocks * ALLOC_BLOCK;
            if (start <= prev_end) {
                if (end > prev_end) {
                    txn_free[out - 1].blocks =
                        (uint32_t)((end - txn_free[out - 1].start) / ALLOC_BLOCK);
                }
                continue;
            }
        }
        txn_free[out++] = txn_free[i];
    }
    txn_free_count = out;
}

uint32_t btrfs_alloc_txn_alloc_count(void) {
    return txn_alloc_count;
}

int btrfs_alloc_txn_alloc_at(uint32_t index, uint64_t* start, uint32_t* blocks,
                             int* is_data) {
    if (index >= txn_alloc_count || !start || !blocks) return -1;
    *start = txn_alloc[index].start;
    *blocks = txn_alloc[index].blocks;
    if (is_data) *is_data = txn_alloc[index].is_data;
    return 0;
}

uint32_t btrfs_alloc_txn_free_count(void) {
    txn_coalesce_frees();
    return txn_free_count;
}

int btrfs_alloc_txn_free_at(uint32_t index, uint64_t* start, uint32_t* blocks) {
    txn_coalesce_frees();
    if (index >= txn_free_count || !start || !blocks) return -1;
    *start = txn_free[index].start;
    *blocks = txn_free[index].blocks;
    return 0;
}

uint64_t btrfs_alloc_chunk_logical(void) {
    return alloc_state.chunk_logical;
}

uint64_t btrfs_alloc_chunk_length(void) {
    return alloc_state.chunk_length;
}

/* ------------------------------------------------------------------ */
/* Mount and transaction bookkeeping                                   */
/* ------------------------------------------------------------------ */

int btrfs_alloc_load(void) {
    alloc_ready = 0;
    alloc_in_txn = 0;
    deferred_count = 0;

    if (!btrfs_fs.device) return -1;
    uint64_t physical = 0;
    if (btrfs_map_logical(BTRFS_ALLOC_STATE_OFFSET, &physical) != 0) {
        serial_puts("[btrfs] allocator: state block is not mapped\n");
        return -1;
    }

    uint8_t raw[BTRFS_ALLOC_STATE_SIZE];
    uint32_t lba = (uint32_t)(physical / DEVICE_SECTOR);
    for (uint32_t i = 0; i < BTRFS_ALLOC_STATE_SIZE / DEVICE_SECTOR; i++) {
        if (block_cache_read(btrfs_fs.device, lba + i,
                             raw + i * DEVICE_SECTOR) != (int)DEVICE_SECTOR) {
            serial_puts("[btrfs] allocator: failed to read state block\n");
            return -1;
        }
    }

    memcpy(&alloc_state, raw, sizeof(alloc_state));
    if (memcmp(alloc_state.magic, BTRFS_ALLOC_MAGIC, 8) != 0) {
        serial_puts("[btrfs] allocator: no NovaT allocator state\n");
        return -1;
    }
    if (alloc_state.version != BTRFS_ALLOC_VERSION) {
        serial_printf("[btrfs] allocator: unsupported state version %u "
                      "(expected %u)\n",
                      (unsigned)alloc_state.version,
                      (unsigned)BTRFS_ALLOC_VERSION);
        return -1;
    }

    uint8_t stored[BTRFS_CSUM_SIZE];
    memcpy(stored, alloc_state.checksum, sizeof(stored));
    btrfs_alloc_state_t check = alloc_state;
    state_checksum(&check);
    if (memcmp(stored, check.checksum, sizeof(stored)) != 0) {
        serial_puts("[btrfs] allocator: state checksum mismatch\n");
        return -1;
    }
    if (!state_block_valid(&alloc_state)) {
        serial_puts("[btrfs] allocator: state does not match the chunk map\n");
        return -1;
    }

    alloc_ready = 1;
    serial_printf("[btrfs] allocator: cursor=%llx ranges=%u next_inode=%llu\n",
                  (unsigned long long)alloc_state.cursor,
                  alloc_state.free_count,
                  (unsigned long long)alloc_state.next_inode);
    return 0;
}

int btrfs_alloc_is_ready(void) {
    return alloc_ready;
}

int btrfs_alloc_snapshot(void) {
    if (!alloc_ready) return -1;
    alloc_snapshot = alloc_state;
    deferred_count = 0;
    alloc_plan_valid = 0;
    txn_reset();
    alloc_in_txn = 1;
    return 0;
}

int btrfs_alloc_plan_checkpoint(void) {
    if (!alloc_ready || !alloc_in_txn) return -1;
    if (alloc_plan_valid) return -1;
    alloc_plan_state = alloc_state;
    alloc_plan_deferred_count = deferred_count;
    alloc_plan_txn_alloc_count = txn_alloc_count;
    alloc_plan_txn_free_count = txn_free_count;
    if (deferred_count > 0) {
        memcpy(alloc_plan_deferred, deferred,
               deferred_count * sizeof(alloc_range_t));
    }
    if (txn_alloc_count > 0) {
        memcpy(alloc_plan_txn_alloc, txn_alloc,
               txn_alloc_count * sizeof(alloc_range_t));
    }
    if (txn_free_count > 0) {
        memcpy(alloc_plan_txn_free, txn_free,
               txn_free_count * sizeof(alloc_range_t));
    }
    alloc_plan_valid = 1;
    return 0;
}

void btrfs_alloc_plan_restore(void) {
    if (!alloc_plan_valid) return;
    alloc_state = alloc_plan_state;
    deferred_count = alloc_plan_deferred_count;
    txn_alloc_count = alloc_plan_txn_alloc_count;
    txn_free_count = alloc_plan_txn_free_count;
    if (deferred_count > 0) {
        memcpy(deferred, alloc_plan_deferred,
               deferred_count * sizeof(alloc_range_t));
    }
    if (txn_alloc_count > 0) {
        memcpy(txn_alloc, alloc_plan_txn_alloc,
               txn_alloc_count * sizeof(alloc_range_t));
    }
    if (txn_free_count > 0) {
        memcpy(txn_free, alloc_plan_txn_free,
               txn_free_count * sizeof(alloc_range_t));
    }
    alloc_plan_valid = 0;
}

void btrfs_alloc_rollback(void) {
    if (!alloc_in_txn) return;
    alloc_state = alloc_snapshot;
    deferred_count = 0;
    txn_reset();
    alloc_in_txn = 0;
    alloc_plan_valid = 0;
}

/* ------------------------------------------------------------------ */
/* Allocation                                                          */
/* ------------------------------------------------------------------ */

int btrfs_alloc_block(uint64_t* logical_out) {
    if (!alloc_ready || !logical_out) return -1;

    uint64_t end = alloc_state.chunk_logical + alloc_state.chunk_length;
    uint64_t logical = 0;

    /* Reuse the tail of the newest free range; ranges are coalesced, so this
     * keeps packed allocations inside as few ranges as possible. */
    if (alloc_state.free_count > 0) {
        uint32_t index = alloc_state.free_count - 1;
        uint64_t start = range_start(&alloc_state, index);
        uint32_t blocks = range_blocks(&alloc_state, index);
        logical = start + (uint64_t)(blocks - 1) * ALLOC_BLOCK;
        if (blocks == 1) {
            range_remove(&alloc_state, index);
        } else {
            range_set(&alloc_state, index, start, blocks - 1);
        }
    }
    if (logical == 0) {
        if (alloc_state.cursor + ALLOC_BLOCK > end) {
            serial_printf("[btrfs] allocator: chunk is full (cursor=%llx end=%llx)\n",
                          (unsigned long long)alloc_state.cursor,
                          (unsigned long long)end);
            return -1;
        }
        logical = alloc_state.cursor;
        alloc_state.cursor += ALLOC_BLOCK;
    }

    alloc_state.bytes_used += ALLOC_BLOCK;
    if (txn_record_alloc(logical, 1, 0) != 0) return -1;
    *logical_out = logical;
    return 0;
}

int btrfs_alloc_run(uint32_t blocks, uint64_t* logical_out) {
    if (!alloc_ready || !logical_out || blocks == 0) return -1;

    uint64_t end = alloc_state.chunk_logical + alloc_state.chunk_length;
    uint64_t bytes = (uint64_t)blocks * ALLOC_BLOCK;

    /* Appending at the cursor is the fast path and keeps a file's extents
     * physically sequential, which is what later range rewrites rely on. */
    if (alloc_state.cursor + bytes <= end) {
        uint64_t logical = alloc_state.cursor;
        alloc_state.cursor += bytes;
        alloc_state.bytes_used += bytes;
        if (txn_record_alloc(logical, blocks, 1) != 0) return -1;
        *logical_out = logical;
        return 0;
    }

    for (uint32_t n = alloc_state.free_count; n > 0; n--) {
        uint32_t index = n - 1;
        uint32_t have = range_blocks(&alloc_state, index);
        if (have < blocks) continue;
        uint64_t start = range_start(&alloc_state, index);
        if (have == blocks) {
            range_remove(&alloc_state, index);
        } else {
            range_set(&alloc_state, index, start + bytes, have - blocks);
        }
        alloc_state.bytes_used += bytes;
        if (txn_record_alloc(start, blocks, 1) != 0) return -1;
        *logical_out = start;
        return 0;
    }

    serial_printf("[btrfs] allocator: no contiguous %u-block run "
                  "(cursor=%llx end=%llx)\n",
                  blocks, (unsigned long long)alloc_state.cursor,
                  (unsigned long long)end);
    return -1;
}

/* ------------------------------------------------------------------ */
/* Freeing                                                             */
/* ------------------------------------------------------------------ */

/* Queue one free range for the commit point. The range is coalesced with the
 * persisted list by prepare_commit(), so allocations made earlier in the same
 * transaction can never observe it. */
static int defer_free(uint64_t start, uint32_t blocks) {
    if (!alloc_ready) return -1;
    if (blocks == 0) return 0;

    uint64_t end = alloc_state.chunk_logical + alloc_state.chunk_length;
    uint64_t bytes = (uint64_t)blocks * ALLOC_BLOCK;
    if ((start % ALLOC_BLOCK) != 0 || start < alloc_state.chunk_logical ||
        start + bytes > end) {
        /* Other chunks are outside the extent tree's scope and are not
         * managed by this allocator. */
        serial_printf("[btrfs] allocator: skipping free outside chunk: %llx\n",
                      (unsigned long long)start);
        return 0;
    }

    if (start <= BTRFS_ALLOC_STATE_OFFSET &&
        start + bytes > BTRFS_ALLOC_STATE_OFFSET) {
        uint64_t before = (BTRFS_ALLOC_STATE_OFFSET - start) / ALLOC_BLOCK;
        uint64_t after_start = BTRFS_ALLOC_STATE_OFFSET + ALLOC_BLOCK;
        uint32_t after = (uint32_t)((start + bytes - after_start) / ALLOC_BLOCK);
        if (before > 0 && defer_free(start, (uint32_t)before) != 0) return -1;
        if (after > 0 && defer_free(after_start, after) != 0) return -1;
        return 0;
    }

    /* Reject duplicates: a double free would corrupt bytes_used and could make
     * the same block hand out twice after the commit. */
    for (uint32_t i = 0; i < deferred_count; i++) {
        if (deferred[i].start == start) return 0;
    }
    for (uint32_t i = 0; i < alloc_state.free_count; i++) {
        uint64_t other_start = range_start(&alloc_state, i);
        uint64_t other_end =
            other_start + (uint64_t)range_blocks(&alloc_state, i) * ALLOC_BLOCK;
        if (start >= other_start && start + bytes <= other_end) return 0;
    }

    if (deferred_count >= BTRFS_ALLOC_MAX_RANGES) {
        serial_puts("[btrfs] allocator: deferred free list is full\n");
        return -1;
    }
    deferred[deferred_count].start = start;
    deferred[deferred_count].blocks = blocks;
    deferred_count++;
    if (alloc_state.bytes_used >= bytes) {
        alloc_state.bytes_used -= bytes;
    } else {
        alloc_state.bytes_used = 0;
    }
    return 0;
}

int btrfs_alloc_free(uint64_t logical) {
    if (txn_record_free(logical, 1) != 0) return -1;
    return defer_free(logical, 1);
}

int btrfs_alloc_free_range(uint64_t logical, uint32_t bytes) {
    if (!alloc_ready) return -1;
    if ((logical % ALLOC_BLOCK) != 0 || (bytes % ALLOC_BLOCK) != 0 ||
        bytes == 0) {
        serial_printf("[btrfs] allocator: unaligned free range %llx+%u\n",
                      (unsigned long long)logical, bytes);
        return -1;
    }
    if (txn_record_free(logical, bytes / ALLOC_BLOCK) != 0) return -1;
    return defer_free(logical, bytes / ALLOC_BLOCK);
}

int btrfs_alloc_prepare_commit(void) {
    if (!alloc_ready) return -1;

    for (uint32_t i = 0; i < deferred_count; i++) {
        if (range_add(&alloc_state, deferred[i].start,
                      deferred[i].blocks) != 0) {
            serial_puts("[btrfs] allocator: free range list is full\n");
            return -1;
        }
    }
    deferred_count = 0;

    /* Fold free ranges that touch the append cursor back into the cursor. This
     * is deferred to the commit point: earlier allocations in this transaction
     * must not reuse blocks that the old tree still references. */
    uint64_t base = alloc_state.chunk_logical;
    if (base < BTRFS_ALLOC_STATE_OFFSET + ALLOC_BLOCK) {
        base = BTRFS_ALLOC_STATE_OFFSET + ALLOC_BLOCK;
    }
    for (;;) {
        int found = -1;
        for (uint32_t i = 0; i < alloc_state.free_count; i++) {
            uint64_t start = range_start(&alloc_state, i);
            uint64_t end =
                start + (uint64_t)range_blocks(&alloc_state, i) * ALLOC_BLOCK;
            if (end == alloc_state.cursor && start >= base) {
                found = (int)i;
                break;
            }
        }
        if (found < 0) break;
        alloc_state.cursor = range_start(&alloc_state, (uint32_t)found);
        range_remove(&alloc_state, (uint32_t)found);
    }

    return 0;
}

void btrfs_alloc_finish(void) {
    deferred_count = 0;
    alloc_plan_valid = 0;
    txn_reset();
    alloc_in_txn = 0;
}

int btrfs_alloc_serialize(uint8_t out[BTRFS_ALLOC_STATE_SIZE]) {
    if (!alloc_ready || !out) return -1;

    btrfs_alloc_state_t copy = alloc_state;
    for (uint32_t i = copy.free_count * 2; i < BTRFS_ALLOC_MAX_FREE; i++) {
        copy.free[i] = 0;
    }
    state_checksum(&copy);
    memcpy(out, &copy, sizeof(copy));
    return 0;
}

uint64_t btrfs_alloc_next_inode(void) {
    return alloc_state.next_inode++;
}

uint64_t btrfs_alloc_next_dir_index(void) {
    return alloc_state.next_dir_index++;
}

uint64_t btrfs_alloc_bytes_used(void) {
    return alloc_state.bytes_used;
}
