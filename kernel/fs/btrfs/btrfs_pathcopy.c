/* NovaT Btrfs A2b path-copy B-tree updates. See <fs/btrfs_pathcopy.h>. */

#include <fs/btrfs_pathcopy.h>
#include <fs/btrfs_tree.h>
#include <fs/btrfs_journal.h>
#include <fs/btrfs_alloc.h>
#include <drivers/block.h>
#include <drivers/serial.h>
#include <mm/heap.h>
#include <lib/string.h>
#include <crypto.h>

#define PC_MAX_LEAF_ITEMS \
    ((BTRFS_NODE_SIZE - BTRFS_HEADER_SIZE) / (uint32_t)sizeof(btrfs_item_t))
#define PC_MAX_ENTRIES  (BTRFS_PC_MAX_CHANGES + (int)PC_MAX_LEAF_ITEMS)
#define PC_MAX_RESULT   256
#define PC_MAX_PTRS     (PC_MAX_ENTRIES + PC_MAX_RESULT)

typedef struct {
    btrfs_key_t key;
    const uint8_t* data;
    uint32_t size;
} pc_entry_t;

typedef struct {
    btrfs_key_t key;
    const uint8_t* data;
    uint32_t size;
    int remove;
    uint32_t order;
} pc_change_t;

typedef struct {
    btrfs_key_t max_key;
    uint64_t bytenr;
    uint64_t generation;
} pc_ptr_t;

/* The per-update scratch workspace is allocated from the kernel heap so the
 * kernel BSS stays below the 0x400000 ring-3 user base. */
typedef struct {
    pc_change_t changes[BTRFS_PC_MAX_CHANGES];
    pc_entry_t leaf_entries[PC_MAX_ENTRIES];
    btrfs_node_t old_nodes[BTRFS_MAX_LEVEL];
    pc_ptr_t work[BTRFS_MAX_LEVEL][PC_MAX_PTRS];
    pc_ptr_t result[BTRFS_MAX_LEVEL][PC_MAX_RESULT];
} pc_scratch_t;

static pc_change_t* pc_changes;
static pc_entry_t* pc_leaf_entries;
static btrfs_node_t* pc_old_nodes;
static pc_ptr_t (*pc_work)[PC_MAX_PTRS];
static pc_ptr_t (*pc_result)[PC_MAX_RESULT];
static uint8_t pc_write_buf[BTRFS_NODE_SIZE];

static btrfs_pc_block_t pc_new_blocks[BTRFS_PC_MAX_BLOCKS];
static uint32_t pc_new_count;
static btrfs_pc_block_t pc_old_blocks[BTRFS_PC_MAX_BLOCKS];
static uint32_t pc_old_count;

static const uint64_t* pc_prealloc;
static uint32_t pc_prealloc_count;
static uint32_t pc_prealloc_used;
static int pc_journal;
static uint64_t pc_owner;
static uint64_t pc_generation;

static void pc_init_header(uint8_t* buf, uint64_t bytenr, uint64_t owner,
                           uint64_t generation, uint32_t nritems,
                           uint8_t level) {
    memset(buf, 0, BTRFS_NODE_SIZE);
    btrfs_node_header_t* h = (btrfs_node_header_t*)buf;
    memcpy(h->fsid, btrfs_fs.sb.fsid, BTRFS_FSID_SIZE);
    h->bytenr = bytenr;
    h->flags = 0;
    memcpy(h->chunk_uuid, btrfs_fs.chunk_uuid, 16);
    h->generation = generation;
    h->owner = owner;
    h->nritems = nritems;
    h->level = level;
}

static void pc_finish_node(uint8_t* buf) {
    memset(buf, 0, BTRFS_CSUM_SIZE);
    blake2b(buf, BTRFS_CSUM_SIZE, buf + BTRFS_CSUM_SIZE,
            BTRFS_NODE_SIZE - BTRFS_CSUM_SIZE);
}

static int pc_emit_node(uint8_t* buf, uint64_t logical) {
    pc_finish_node(buf);
    if (!pc_journal) return 0;
    uint64_t physical = 0;
    if (btrfs_map_logical(logical, &physical) != 0) return -1;
    return btrfs_journal_add(physical, buf, BTRFS_NODE_SIZE);
}

static int pc_alloc_block(uint64_t* logical) {
    if (pc_prealloc) {
        if (pc_prealloc_used >= pc_prealloc_count) {
            serial_puts("[btrfs] pathcopy: preallocated block list exhausted\n");
            return -1;
        }
        *logical = pc_prealloc[pc_prealloc_used++];
        return 0;
    }
    return btrfs_alloc_block(logical);
}

static int pc_record_new(uint64_t bytenr, uint8_t level) {
    for (uint32_t i = 0; i < pc_new_count; i++) {
        if (pc_new_blocks[i].bytenr == bytenr) return 0;
    }
    if (pc_new_count >= BTRFS_PC_MAX_BLOCKS) {
        serial_puts("[btrfs] pathcopy: too many new tree blocks\n");
        return -1;
    }
    btrfs_pc_block_t* block = &pc_new_blocks[pc_new_count++];
    block->bytenr = bytenr;
    block->owner = pc_owner;
    block->generation = pc_generation;
    block->level = level;
    return 0;
}

static int pc_record_old(uint64_t bytenr, uint64_t owner, uint64_t generation,
                         uint8_t level) {
    if (bytenr == 0) return 0;
    for (uint32_t i = 0; i < pc_old_count; i++) {
        if (pc_old_blocks[i].bytenr == bytenr) return 0;
    }
    if (pc_old_count >= BTRFS_PC_MAX_BLOCKS) {
        serial_puts("[btrfs] pathcopy: too many old tree blocks\n");
        return -1;
    }
    btrfs_pc_block_t* block = &pc_old_blocks[pc_old_count++];
    block->bytenr = bytenr;
    block->owner = owner;
    block->generation = generation;
    block->level = level;
    return btrfs_alloc_free(bytenr);
}

static int pc_upper_bound_changes(int lo, int hi, const btrfs_key_t* key) {
    int first = lo;
    while (lo < hi) {
        int mid = lo + (hi - lo) / 2;
        if (btrfs_key_cmp(&pc_changes[mid].key, key) <= 0) lo = mid + 1;
        else hi = mid;
    }
    return lo < first ? first : lo;
}

static int pc_build_leaf(const pc_entry_t* entries, uint32_t start,
                         uint32_t end, uint64_t logical, pc_ptr_t* out) {
    uint32_t n = end - start;
    pc_init_header(pc_write_buf, logical, pc_owner, pc_generation, n, 0);

    uint32_t data_end = BTRFS_NODE_SIZE;
    for (uint32_t i = start; i < end; i++) {
        uint32_t size = entries[i].size;
        if (size > data_end) return -1;
        data_end -= size;
        if (data_end < BTRFS_HEADER_SIZE + n * sizeof(btrfs_item_t)) return -1;
        if (size > 0 && entries[i].data) {
            memcpy(pc_write_buf + data_end, entries[i].data, size);
        }
        btrfs_item_t* ih = (btrfs_item_t*)(pc_write_buf + BTRFS_HEADER_SIZE +
                                           (i - start) * sizeof(btrfs_item_t));
        ih->key = entries[i].key;
        ih->offset = data_end - BTRFS_HEADER_SIZE;
        ih->size = size;
    }
    if (pc_emit_node(pc_write_buf, logical) != 0) return -1;

    out->max_key = entries[end - 1].key;
    out->bytenr = logical;
    out->generation = pc_generation;
    return 0;
}

static int pc_mutate_leaf(uint64_t old_bytenr, int lo, int hi,
                          pc_ptr_t* out, uint32_t* out_count) {
    uint32_t old_n = 0;
    if (old_bytenr != 0) {
        if (btrfs_load_node(old_bytenr, &pc_old_nodes[0]) != 0) return -1;
        btrfs_node_t* old = &pc_old_nodes[0];
        if (old->hdr->level != 0 || old->hdr->owner != pc_owner) {
            serial_puts("[btrfs] pathcopy: unexpected leaf header\n");
            return -1;
        }
        if (pc_record_old(old_bytenr, old->hdr->owner, old->hdr->generation,
                          0) != 0) {
            return -1;
        }
        old_n = old->hdr->nritems;
    }

    uint32_t entry_count = 0;
    uint32_t i = 0;
    int j = lo;
    const btrfs_node_t* old = &pc_old_nodes[0];

    while (i < old_n || j < hi) {
        btrfs_item_t ih;
        int have_old = 0;
        if (i < old_n) {
            if (btrfs_leaf_get_item(old, i, &ih) != 0) return -1;
            have_old = 1;
        }
        int take_old = 0;
        int take_change = 0;
        if (have_old && j < hi) {
            int cmp = btrfs_key_cmp(&ih.key, &pc_changes[j].key);
            if (cmp < 0) take_old = 1;
            else if (cmp > 0) take_change = 1;
            else {
                /* Same key: the change replaces or removes the old item. */
                if (pc_changes[j].remove) {
                    i++;
                    j++;
                    continue;
                }
                take_change = 1;
                i++;
            }
        } else if (have_old) {
            take_old = 1;
        } else {
            take_change = 1;
        }

        if (take_old) {
            if (entry_count >= PC_MAX_ENTRIES) return -1;
            void* payload = btrfs_leaf_item_ptr(old, &ih);
            if (!payload && ih.size > 0) return -1;
            pc_entry_t* e = &pc_leaf_entries[entry_count++];
            e->key = ih.key;
            e->data = (const uint8_t*)payload;
            e->size = ih.size;
            i++;
        } else if (take_change) {
            const pc_change_t* change = &pc_changes[j++];
            if (change->remove) continue;
            if (change->size > 0 && !change->data) return -1;
            if (entry_count >= PC_MAX_ENTRIES) return -1;
            pc_entry_t* e = &pc_leaf_entries[entry_count++];
            e->key = change->key;
            e->data = (const uint8_t*)change->data;
            e->size = change->size;
        }
    }

    if (entry_count == 0) {
        *out_count = 0;
        return 0;
    }

    uint32_t count = 0;
    uint32_t start = 0;
    while (start < entry_count) {
        uint32_t end = start;
        uint32_t data_sum = 0;
        while (end < entry_count) {
            uint32_t next_data = data_sum + pc_leaf_entries[end].size;
            uint32_t next_n = end - start + 1;
            if (BTRFS_HEADER_SIZE + next_n * (uint32_t)sizeof(btrfs_item_t) +
                    next_data > BTRFS_NODE_SIZE) {
                break;
            }
            data_sum = next_data;
            end++;
        }
        if (end == start) {
            serial_printf("[btrfs] pathcopy: item %u (%u bytes) does not fit a "
                          "leaf\n",
                          start, pc_leaf_entries[start].size);
            return -1;
        }
        if (count >= PC_MAX_RESULT) return -1;
        uint64_t logical = 0;
        if (pc_alloc_block(&logical) != 0) return -1;
        if (pc_record_new(logical, 0) != 0) return -1;
        if (pc_build_leaf(pc_leaf_entries, start, end, logical,
                          &out[count]) != 0) {
            return -1;
        }
        count++;
        start = end;
    }
    *out_count = count;
    return 0;
}

static int pc_build_internal_group(const pc_ptr_t* children, uint32_t start,
                                   uint32_t end, uint64_t logical,
                                   uint8_t level, pc_ptr_t* out) {
    uint32_t n = end - start;
    pc_init_header(pc_write_buf, logical, pc_owner, pc_generation, n, level);
    btrfs_key_ptr_t* ptrs =
        (btrfs_key_ptr_t*)(pc_write_buf + BTRFS_HEADER_SIZE);
    for (uint32_t i = 0; i < n; i++) {
        ptrs[i].key = children[start + i].max_key;
        ptrs[i].blockptr = children[start + i].bytenr;
        ptrs[i].generation = children[start + i].generation;
    }
    if (pc_emit_node(pc_write_buf, logical) != 0) return -1;

    out->max_key = children[end - 1].max_key;
    out->bytenr = logical;
    out->generation = pc_generation;
    return 0;
}

static int pc_emit_level(const pc_ptr_t* children, uint32_t child_count,
                         uint8_t level, pc_ptr_t* out, uint32_t* out_count) {
    uint32_t max_per_node =
        (BTRFS_NODE_SIZE - BTRFS_HEADER_SIZE) /
        (uint32_t)sizeof(btrfs_key_ptr_t);
    uint32_t count = 0;
    uint32_t start = 0;
    while (start < child_count) {
        uint32_t end = start + max_per_node;
        if (end > child_count) end = child_count;
        if (count >= PC_MAX_RESULT) return -1;
        uint64_t logical = 0;
        if (pc_alloc_block(&logical) != 0) return -1;
        if (pc_record_new(logical, level) != 0) return -1;
        if (pc_build_internal_group(children, start, end, logical, level,
                                    &out[count]) != 0) {
            return -1;
        }
        count++;
        start = end;
    }
    *out_count = count;
    return 0;
}

static int pc_mutate_node(uint64_t old_bytenr, uint8_t level, int lo, int hi,
                          pc_ptr_t* out, uint32_t* out_count) {
    if (level == 0) {
        return pc_mutate_leaf(old_bytenr, lo, hi, out, out_count);
    }
    if (old_bytenr == 0) return -1;

    if (btrfs_load_node(old_bytenr, &pc_old_nodes[level]) != 0) return -1;
    btrfs_node_t* old = &pc_old_nodes[level];
    if (old->hdr->level != level || old->hdr->owner != pc_owner) {
        serial_printf("[btrfs] pathcopy: unexpected node level/owner at %llx\n",
                      (unsigned long long)old_bytenr);
        return -1;
    }
    if (pc_record_old(old_bytenr, old->hdr->owner, old->hdr->generation,
                      level) != 0) {
        return -1;
    }

    uint32_t n = old->hdr->nritems;
    if (n == 0) return -1;
    const btrfs_key_ptr_t* ptrs =
        (const btrfs_key_ptr_t*)(old->buf + BTRFS_HEADER_SIZE);
    pc_ptr_t* work = pc_work[level];
    uint32_t work_count = 0;
    int cur = lo;

    for (uint32_t i = 0; i < n; i++) {
        int end = (i + 1 == n) ? hi : pc_upper_bound_changes(cur, hi,
                                                            &ptrs[i].key);
        if (end == cur) {
            if (work_count >= PC_MAX_PTRS) return -1;
            work[work_count].max_key = ptrs[i].key;
            work[work_count].bytenr = ptrs[i].blockptr;
            work[work_count].generation = ptrs[i].generation;
            work_count++;
            continue;
        }

        uint32_t child_count = 0;
        if (pc_mutate_node(ptrs[i].blockptr, (uint8_t)(level - 1), cur, end,
                           pc_result[level - 1], &child_count) != 0) {
            return -1;
        }
        for (uint32_t k = 0; k < child_count; k++) {
            if (work_count >= PC_MAX_PTRS) return -1;
            work[work_count++] = pc_result[level - 1][k];
        }
        cur = end;
    }

    if (work_count == 0) {
        *out_count = 0;
        return 0;
    }
    return pc_emit_level(work, work_count, level, out, out_count);
}

static int pc_sort_and_dedupe(const btrfs_pc_change_t* input, int nchanges) {
    if (nchanges < 0 || nchanges > BTRFS_PC_MAX_CHANGES) return -1;
    for (int i = 0; i < nchanges; i++) {
        const btrfs_pc_change_t* src = &input[i];
        if (src->remove) {
            if (src->key.type == 0 && src->key.objectid == 0) return -1;
        } else if (src->size > 0 && !src->data) {
            return -1;
        }
        pc_changes[i].key = src->key;
        pc_changes[i].data = (const uint8_t*)src->data;
        pc_changes[i].size = src->size;
        pc_changes[i].remove = src->remove ? 1 : 0;
        pc_changes[i].order = (uint32_t)i;
    }

    /* Stable insertion sort by key, then original order within a key. */
    for (int i = 1; i < nchanges; i++) {
        pc_change_t item = pc_changes[i];
        int j = i - 1;
        while (j >= 0) {
            int cmp = btrfs_key_cmp(&pc_changes[j].key, &item.key);
            if (cmp < 0 || (cmp == 0 && pc_changes[j].order < item.order)) break;
            pc_changes[j + 1] = pc_changes[j];
            j--;
        }
        pc_changes[j + 1] = item;
    }

    /* Collapse duplicate keys: the last original change wins. */
    int out = 0;
    for (int i = 0; i < nchanges; ) {
        int j = i + 1;
        while (j < nchanges &&
               btrfs_key_cmp(&pc_changes[i].key, &pc_changes[j].key) == 0) {
            j++;
        }
        pc_changes[out++] = pc_changes[j - 1];
        i = j;
    }
    return out;
}

void btrfs_pc_set_prealloc(const uint64_t* addrs, uint32_t count) {
    pc_prealloc = addrs;
    pc_prealloc_count = count;
    pc_prealloc_used = 0;
}

void btrfs_pc_clear_prealloc(void) {
    pc_prealloc = NULL;
    pc_prealloc_count = 0;
    pc_prealloc_used = 0;
}

uint32_t btrfs_pc_new_count(void) { return pc_new_count; }

const btrfs_pc_block_t* btrfs_pc_new_at(uint32_t index) {
    if (index >= pc_new_count) return NULL;
    return &pc_new_blocks[index];
}

uint32_t btrfs_pc_old_count(void) { return pc_old_count; }

const btrfs_pc_block_t* btrfs_pc_old_at(uint32_t index) {
    if (index >= pc_old_count) return NULL;
    return &pc_old_blocks[index];
}

static int pc_update_impl(uint64_t owner, uint64_t old_root, uint8_t old_level,
                          uint64_t generation,
                          const btrfs_pc_change_t* changes, int nchanges,
                          int allow_empty, int journal,
                          uint64_t* new_root, uint8_t* new_level,
                          uint32_t* blocks_out) {
    if (!changes && nchanges > 0) return -1;
    if (pc_prealloc && !journal) return -1;

    pc_owner = owner;
    pc_generation = generation;
    pc_journal = journal ? 1 : 0;
    pc_new_count = 0;
    pc_old_count = 0;

    int n = pc_sort_and_dedupe(changes, nchanges);
    if (n < 0) {
        serial_puts("[btrfs] pathcopy: invalid change list\n");
        return -1;
    }

    uint8_t root_level = 0;
    uint32_t root_count = 0;
    if (old_root != 0) {
        root_level = old_level;
        if (pc_mutate_node(old_root, root_level, 0, n,
                           pc_result[root_level], &root_count) != 0) {
            return -1;
        }
    } else {
        root_level = 0;
        if (pc_mutate_leaf(0, 0, n, pc_result[0], &root_count) != 0) {
            return -1;
        }
    }

    if (root_count == 0) {
        if (!allow_empty) {
            serial_puts("[btrfs] pathcopy: refusing to write an empty tree\n");
            return -1;
        }
        uint64_t logical = 0;
        if (pc_alloc_block(&logical) != 0) return -1;
        if (pc_record_new(logical, 0) != 0) return -1;
        pc_init_header(pc_write_buf, logical, pc_owner, pc_generation, 0, 0);
        if (pc_emit_node(pc_write_buf, logical) != 0) return -1;
        *new_root = logical;
        *new_level = 0;
        if (blocks_out) *blocks_out = pc_new_count;
        return 0;
    }

    while (root_count > 1) {
        if ((int)root_level + 1 >= BTRFS_MAX_LEVEL) return -1;
        uint32_t next_count = 0;
        if (pc_emit_level(pc_result[root_level], root_count,
                          (uint8_t)(root_level + 1),
                          pc_result[root_level + 1], &next_count) != 0) {
            return -1;
        }
        root_level++;
        root_count = next_count;
    }

    if (root_count != 1) return -1;
    *new_root = pc_result[root_level][0].bytenr;
    *new_level = root_level;
    if (blocks_out) *blocks_out = pc_new_count;
    return 0;
}

int btrfs_pc_update(uint64_t owner, uint64_t old_root, uint8_t old_level,
                    uint64_t generation,
                    const btrfs_pc_change_t* changes, int nchanges,
                    int allow_empty, int journal,
                    uint64_t* new_root, uint8_t* new_level,
                    uint32_t* blocks_out) {
    pc_scratch_t* scratch =
        (pc_scratch_t*)malloc((uint32_t)sizeof(pc_scratch_t));
    if (!scratch) {
        serial_puts("[btrfs] pathcopy: out of memory\n");
        return -1;
    }
    pc_changes = scratch->changes;
    pc_leaf_entries = scratch->leaf_entries;
    pc_old_nodes = scratch->old_nodes;
    pc_work = scratch->work;
    pc_result = scratch->result;

    int rc = pc_update_impl(owner, old_root, old_level, generation, changes,
                            nchanges, allow_empty, journal, new_root,
                            new_level, blocks_out);

    pc_changes = NULL;
    pc_leaf_entries = NULL;
    pc_old_nodes = NULL;
    pc_work = NULL;
    pc_result = NULL;
    free(scratch);
    return rc;
}
