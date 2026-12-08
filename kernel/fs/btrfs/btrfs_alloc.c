/* NovaT S2 extent allocator. See <fs/btrfs_alloc.h> for the on-disk layout. */

#include <fs/btrfs_alloc.h>
#include <fs/btrfs.h>
#include <drivers/block.h>
#include <drivers/block_cache.h>
#include <drivers/serial.h>
#include <lib/string.h>
#include <crypto.h>

#define DEVICE_SECTOR 512u

static btrfs_alloc_state_t alloc_state;
static btrfs_alloc_state_t alloc_snapshot;
static uint64_t deferred_free[BTRFS_ALLOC_MAX_FREE];
static uint32_t deferred_count;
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

static int state_block_valid(const btrfs_alloc_state_t* state) {
    if (memcmp(state->magic, BTRFS_ALLOC_MAGIC, 8) != 0) return 0;
    if (state->version != BTRFS_ALLOC_VERSION) return 0;
    if (state->free_count > BTRFS_ALLOC_MAX_FREE) return 0;

    btrfs_chunk_map_t* map = alloc_chunk_map();
    if (!map) return 0;
    if (state->chunk_logical != map->logical ||
        state->chunk_length != map->length) {
        return 0;
    }
    if (state->cursor < map->logical || state->cursor > map->logical + map->length) {
        return 0;
    }
    if (state->cursor < BTRFS_ALLOC_STATE_OFFSET + BTRFS_ALLOC_STATE_SIZE) {
        return 0;
    }
    for (uint32_t i = 0; i < state->free_count; i++) {
        uint64_t block = state->free[i];
        if ((block % BTRFS_ALLOC_STATE_SIZE) != 0 ||
            block < map->logical ||
            block + BTRFS_ALLOC_STATE_SIZE > map->logical + map->length) {
            return 0;
        }
    }
    return 1;
}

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
    serial_printf("[btrfs] allocator: cursor=%llx free=%u next_inode=%llu\n",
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
    alloc_in_txn = 1;
    return 0;
}

void btrfs_alloc_rollback(void) {
    if (!alloc_in_txn) return;
    alloc_state = alloc_snapshot;
    deferred_count = 0;
    alloc_in_txn = 0;
}

int btrfs_alloc_block(uint64_t* logical_out) {
    if (!alloc_ready || !logical_out) return -1;

    uint64_t end = alloc_state.chunk_logical + alloc_state.chunk_length;
    uint64_t logical = 0;
    while (alloc_state.free_count > 0) {
        logical = alloc_state.free[--alloc_state.free_count];
        if ((logical % BTRFS_ALLOC_STATE_SIZE) == 0 &&
            logical >= alloc_state.chunk_logical &&
            logical + BTRFS_ALLOC_STATE_SIZE <= end &&
            logical != BTRFS_ALLOC_STATE_OFFSET) {
            break;
        }
        logical = 0;
    }
    if (logical == 0) {
        if (alloc_state.cursor + BTRFS_ALLOC_STATE_SIZE > end) {
            serial_printf("[btrfs] allocator: chunk is full (cursor=%llx end=%llx)\n",
                          (unsigned long long)alloc_state.cursor,
                          (unsigned long long)end);
            return -1;
        }
        logical = alloc_state.cursor;
        alloc_state.cursor += BTRFS_ALLOC_STATE_SIZE;
    }

    alloc_state.bytes_used += BTRFS_ALLOC_STATE_SIZE;
    *logical_out = logical;
    return 0;
}

int btrfs_alloc_free(uint64_t logical) {
    if (!alloc_ready) return -1;

    uint64_t end = alloc_state.chunk_logical + alloc_state.chunk_length;
    if ((logical % BTRFS_ALLOC_STATE_SIZE) != 0 ||
        logical < alloc_state.chunk_logical ||
        logical + BTRFS_ALLOC_STATE_SIZE > end) {
        /* Data in another chunk is left to the (future) extent tree. */
        serial_printf("[btrfs] allocator: skipping free outside chunk: %llx\n",
                      (unsigned long long)logical);
        return 0;
    }
    if (logical == BTRFS_ALLOC_STATE_OFFSET) return 0;

    for (uint32_t i = 0; i < deferred_count; i++) {
        if (deferred_free[i] == logical) return 0;
    }
    for (uint32_t i = 0; i < alloc_state.free_count; i++) {
        if (alloc_state.free[i] == logical) return 0;
    }
    if (deferred_count >= BTRFS_ALLOC_MAX_FREE) {
        serial_puts("[btrfs] allocator: deferred free list is full\n");
        return -1;
    }
    deferred_free[deferred_count++] = logical;
    return 0;
}

int btrfs_alloc_prepare_commit(void) {
    if (!alloc_ready) return -1;

    for (uint32_t i = 0; i < deferred_count; i++) {
        uint64_t block = deferred_free[i];
        int duplicate = 0;
        for (uint32_t j = 0; j < alloc_state.free_count; j++) {
            if (alloc_state.free[j] == block) {
                duplicate = 1;
                break;
            }
        }
        if (duplicate) continue;
        if (alloc_state.free_count >= BTRFS_ALLOC_MAX_FREE) {
            serial_puts("[btrfs] allocator: free list is full\n");
            return -1;
        }
        alloc_state.free[alloc_state.free_count++] = block;
        if (alloc_state.bytes_used >= BTRFS_ALLOC_STATE_SIZE) {
            alloc_state.bytes_used -= BTRFS_ALLOC_STATE_SIZE;
        } else {
            alloc_state.bytes_used = 0;
        }
    }

    deferred_count = 0;
    return 0;
}

void btrfs_alloc_finish(void) {
    deferred_count = 0;
    alloc_in_txn = 0;
}

int btrfs_alloc_serialize(uint8_t out[BTRFS_ALLOC_STATE_SIZE]) {
    if (!alloc_ready || !out) return -1;

    btrfs_alloc_state_t copy = alloc_state;
    for (uint32_t i = copy.free_count; i < BTRFS_ALLOC_MAX_FREE; i++) {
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
