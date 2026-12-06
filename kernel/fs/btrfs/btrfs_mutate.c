/*
 * NovaT_OS Btrfs S2 tree mutation.
 *
 * The S2 implementation rebuilds the filesystem tree (and the root tree) from
 * its items on every metadata change. Packing the items into leaves and key
 * pointer nodes exercises the same split/merge layout rules as an incremental
 * B-tree: a leaf is split when the next item does not fit, and deleting items
 * repacks the remaining items into fewer nodes, merging underfull leaves. Every
 * new node is a fresh CoW block, every old node is freed after the transaction
 * commits, and all new blocks plus the allocator state and superblock go
 * through the S1 redo journal in one commit.
 *
 * Bounded by design:
 *   - at most MUT_MAX_ITEMS items and 128 KiB of item payload per tree;
 *   - the extent tree is not maintained; allocation state lives in the NovaT
 *     allocator block (see <fs/btrfs_alloc.h>);
 *   - only the primary superblock copy is rewritten;
 *   - freeing a data extent also prunes the matching checksum items (S3).
 */

#include <fs/btrfs.h>
#include <fs/btrfs_tree.h>
#include <fs/btrfs_journal.h>
#include <fs/btrfs_alloc.h>
#include <fs/btrfs_mutate.h>
#include <drivers/block.h>
#include <drivers/block_cache.h>
#include <drivers/serial.h>
#include <drivers/timer.h>
#include <fs/vfs.h>
#include <lib/string.h>
#include <crypto.h>

#define MUT_MAX_ITEMS       512
#define MUT_ITEM_DATA_MAX   (128u * 1024u)
#define MUT_MAX_CHILDREN    512
#define MUT_MAX_OLD_BLOCKS  512
#define MUT_MAX_CHANGES     24
#define MUT_MAX_NAME        255
#define MUT_MAX_FREE_RANGES 64

typedef struct {
    btrfs_key_t key;
    uint32_t size;
    uint32_t offset;
} mut_item_t;

typedef struct {
    btrfs_key_t max_key;
    uint64_t bytenr;
    uint64_t generation;
} mut_child_t;

typedef btrfs_change_t mut_change_t;

/* Data ranges released by free_inode_extents(), used to prune checksum items. */
typedef struct {
    uint64_t start;
    uint64_t end;
} mut_range_t;

static mut_item_t mut_items[MUT_MAX_ITEMS];
static uint8_t mut_data[MUT_ITEM_DATA_MAX];
static mut_child_t mut_children[MUT_MAX_CHILDREN];
static mut_child_t mut_next_children[MUT_MAX_CHILDREN];
static uint64_t mut_old_blocks[MUT_MAX_OLD_BLOCKS];
static uint32_t mut_old_count;
static mut_range_t mut_free_ranges[MUT_MAX_FREE_RANGES];
static uint32_t mut_free_range_count;
static btrfs_node_t mut_leaf;
static uint8_t mut_node_buf[BTRFS_NODE_SIZE];
static uint8_t mut_sb_buf[BTRFS_SUPER_INFO_SIZE];

/* ------------------------------------------------------------------ */
/* Small helpers                                                       */
/* ------------------------------------------------------------------ */

static uint32_t crc32c_name(const char* name) {
    /* Matches the fixture generator and btrfs: crc32c with initial ~1 and no
     * final inversion. */
    uint32_t crc = 0xFFFFFFFEu;
    const uint8_t* p = (const uint8_t*)name;
    while (*p) {
        crc ^= *p++;
        for (int i = 0; i < 8; i++) {
            crc = (crc >> 1) ^ (0x82F63B78u & (uint32_t)(-(int32_t)(crc & 1u)));
        }
    }
    return crc;
}

static void init_node_header(uint8_t* buf, uint64_t bytenr, uint64_t owner,
                             uint64_t generation, uint32_t nritems, uint8_t level) {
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

static void finish_node(uint8_t* buf) {
    memset(buf, 0, BTRFS_CSUM_SIZE);
    blake2b(buf, BTRFS_CSUM_SIZE, buf + BTRFS_CSUM_SIZE,
            BTRFS_NODE_SIZE - BTRFS_CSUM_SIZE);
}

static int add_node_to_journal(uint8_t* buf, uint64_t logical) {
    finish_node(buf);
    uint64_t physical = 0;
    if (btrfs_map_logical(logical, &physical) != 0) return -1;
    return btrfs_journal_add(physical, buf, BTRFS_NODE_SIZE);
}

static int record_old_block(uint64_t bytenr) {
    for (uint32_t i = 0; i < mut_old_count; i++) {
        if (mut_old_blocks[i] == bytenr) return 0;
    }
    if (mut_old_count >= MUT_MAX_OLD_BLOCKS) {
        serial_puts("[btrfs] mutate: too many old tree blocks\n");
        return -1;
    }
    mut_old_blocks[mut_old_count++] = bytenr;
    return 0;
}

static void free_old_blocks(void) {
    for (uint32_t i = 0; i < mut_old_count; i++) {
        (void)btrfs_alloc_free(mut_old_blocks[i]);
    }
    mut_old_count = 0;
}

/* ------------------------------------------------------------------ */
/* Item collection and application                                     */
/* ------------------------------------------------------------------ */

static int collect_tree(uint64_t root, mut_item_t* items, uint32_t* count,
                        uint8_t* data, uint32_t* data_used) {
    *count = 0;
    *data_used = 0;

    btrfs_key_t first = { .objectid = 0, .type = 0, .offset = 0 };
    btrfs_path_t path;
    int idx = 0;
    if (btrfs_tree_search_ge(root, &first, &path, &idx, &mut_leaf) != 0) {
        return -1;
    }

    for (;;) {
        for (int l = 0; l <= path.level; l++) {
            if (record_old_block(path.bytenr[l]) != 0) return -1;
        }
        int n = btrfs_leaf_nritems(&mut_leaf);
        for (int i = idx; i < n; i++) {
            btrfs_item_t ih;
            if (btrfs_leaf_get_item(&mut_leaf, i, &ih) != 0) return -1;
            if (*count >= MUT_MAX_ITEMS) {
                serial_printf("[btrfs] mutate: tree has more than %u items\n",
                              MUT_MAX_ITEMS);
                return -1;
            }
            if (ih.size > MUT_ITEM_DATA_MAX - *data_used) {
                serial_printf("[btrfs] mutate: item payload exceeds %u bytes\n",
                              MUT_ITEM_DATA_MAX);
                return -1;
            }
            void* payload = btrfs_leaf_item_ptr(&mut_leaf, &ih);
            if (!payload) return -1;
            mut_item_t* item = &items[*count];
            item->key = ih.key;
            item->size = ih.size;
            item->offset = *data_used;
            memcpy(data + *data_used, payload, ih.size);
            *data_used += ih.size;
            (*count)++;
        }
        if (btrfs_path_next_leaf(&path, &mut_leaf) != 0) break;
        idx = 0;
    }
    return 0;
}

static int item_lower_bound(const mut_item_t* items, uint32_t count,
                            const btrfs_key_t* key) {
    int lo = 0;
    int hi = (int)count;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if (btrfs_key_cmp(&items[mid].key, key) < 0) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

static int item_find(const mut_item_t* items, uint32_t count,
                     const btrfs_key_t* key) {
    int idx = item_lower_bound(items, count, key);
    if (idx < (int)count && btrfs_key_cmp(&items[idx].key, key) == 0) return idx;
    return -1;
}

static int apply_changes(mut_item_t* items, uint32_t* count, uint8_t* data,
                         uint32_t* data_used, const mut_change_t* changes,
                         int nchanges) {
    for (int c = 0; c < nchanges; c++) {
        const mut_change_t* change = &changes[c];
        int idx = item_lower_bound(items, *count, &change->key);
        int found = (idx < (int)*count &&
                     btrfs_key_cmp(&items[idx].key, &change->key) == 0);

        if (change->remove) {
            if (!found) continue;
            for (uint32_t k = (uint32_t)idx; k + 1 < *count; k++) {
                items[k] = items[k + 1];
            }
            (*count)--;
            continue;
        }

        if (change->size > MUT_ITEM_DATA_MAX - *data_used) {
            serial_puts("[btrfs] mutate: item data buffer is full\n");
            return -1;
        }
        uint32_t offset = *data_used;
        memcpy(data + offset, change->data, change->size);
        *data_used += change->size;

        if (found) {
            items[idx].size = change->size;
            items[idx].offset = offset;
        } else {
            for (uint32_t k = *count; k > (uint32_t)idx; k--) {
                items[k] = items[k - 1];
            }
            items[idx].key = change->key;
            items[idx].size = change->size;
            items[idx].offset = offset;
            (*count)++;
        }
    }
    return 0;
}

static int replace_item(mut_item_t* items, uint32_t idx, const void* payload,
                        uint32_t size, uint8_t* data, uint32_t* data_used) {
    if (size > MUT_ITEM_DATA_MAX - *data_used) return -1;
    memcpy(data + *data_used, payload, size);
    items[idx].offset = *data_used;
    items[idx].size = size;
    *data_used += size;
    return 0;
}

/* ------------------------------------------------------------------ */
/* Tree rebuild                                                        */
/* ------------------------------------------------------------------ */

static int build_leaf(const mut_item_t* items, uint32_t start, uint32_t end,
                      const uint8_t* data, uint64_t owner, uint64_t generation,
                      uint64_t bytenr, uint8_t* out) {
    uint32_t n = end - start;
    init_node_header(out, bytenr, owner, generation, n, 0);

    uint32_t data_end = BTRFS_NODE_SIZE;
    for (uint32_t i = start; i < end; i++) {
        if (items[i].size > data_end) return -1;
        data_end -= items[i].size;
        if (data_end < BTRFS_HEADER_SIZE + n * sizeof(btrfs_item_t)) return -1;
        memcpy(out + data_end, data + items[i].offset, items[i].size);

        btrfs_item_t* ih = (btrfs_item_t*)(out + BTRFS_HEADER_SIZE +
                                           (i - start) * sizeof(btrfs_item_t));
        ih->key = items[i].key;
        ih->offset = data_end - BTRFS_HEADER_SIZE;
        ih->size = items[i].size;
    }
    return add_node_to_journal(out, bytenr);
}

static int build_internal(const mut_child_t* children, uint32_t start,
                          uint32_t end, uint64_t owner, uint64_t generation,
                          uint8_t level, uint64_t bytenr, uint8_t* out) {
    uint32_t n = end - start;
    init_node_header(out, bytenr, owner, generation, n, level);

    btrfs_key_ptr_t* ptrs = (btrfs_key_ptr_t*)(out + BTRFS_HEADER_SIZE);
    for (uint32_t i = 0; i < n; i++) {
        ptrs[i].key = children[start + i].max_key;
        ptrs[i].blockptr = children[start + i].bytenr;
        ptrs[i].generation = children[start + i].generation;
    }
    return add_node_to_journal(out, bytenr);
}

static int rebuild_tree_ex(uint64_t owner, uint64_t generation,
                           const mut_item_t* items, uint32_t count,
                           const uint8_t* data, uint64_t* root_out,
                           uint8_t* level_out, uint32_t* blocks_out,
                           int allow_empty) {
    if (count == 0) {
        if (!allow_empty) {
            serial_puts("[btrfs] mutate: refusing to write an empty tree\n");
            return -1;
        }
        /* A real Btrfs checksum tree can legitimately be empty. Emit a single
         * empty leaf so the root item still points at a valid tree block. */
        uint64_t logical = 0;
        if (btrfs_alloc_block(&logical) != 0) return -1;
        init_node_header(mut_node_buf, logical, owner, generation, 0, 0);
        if (add_node_to_journal(mut_node_buf, logical) != 0) return -1;
        mut_children[0].max_key = (btrfs_key_t){ .objectid = 0, .type = 0,
                                                 .offset = 0 };
        mut_children[0].bytenr = logical;
        mut_children[0].generation = generation;
        *root_out = logical;
        *level_out = 0;
        if (blocks_out) *blocks_out = 1;
        return 0;
    }

    uint32_t child_count = 0;
    uint32_t blocks = 0;
    uint32_t start = 0;
    while (start < count) {
        uint32_t end = start;
        uint32_t data_sum = 0;
        while (end < count) {
            uint32_t next_data = data_sum + items[end].size;
            uint32_t next_n = end - start + 1;
            if (BTRFS_HEADER_SIZE + next_n * sizeof(btrfs_item_t) + next_data >
                BTRFS_NODE_SIZE) {
                break;
            }
            data_sum = next_data;
            end++;
        }
        if (end == start) {
            serial_printf("[btrfs] mutate: item %u (%u bytes) does not fit a leaf\n",
                          start, items[start].size);
            return -1;
        }
        if (child_count >= MUT_MAX_CHILDREN) return -1;

        uint64_t logical = 0;
        if (btrfs_alloc_block(&logical) != 0) return -1;
        if (build_leaf(items, start, end, data, owner, generation, logical,
                       mut_node_buf) != 0) {
            return -1;
        }
        mut_children[child_count].max_key = items[end - 1].key;
        mut_children[child_count].bytenr = logical;
        mut_children[child_count].generation = generation;
        child_count++;
        blocks++;
        start = end;
    }

    uint8_t root_level = 0;
    while (child_count > 1) {
        uint32_t max_per_node =
            (BTRFS_NODE_SIZE - BTRFS_HEADER_SIZE) / sizeof(btrfs_key_ptr_t);
        uint32_t next_count = 0;
        uint32_t i = 0;
        while (i < child_count) {
            uint32_t group_end = i + max_per_node;
            if (group_end > child_count) group_end = child_count;
            if (next_count >= MUT_MAX_CHILDREN) return -1;

            uint64_t logical = 0;
            if (btrfs_alloc_block(&logical) != 0) return -1;
            if (build_internal(mut_children, i, group_end, owner, generation,
                               root_level + 1, logical, mut_node_buf) != 0) {
                return -1;
            }
            mut_next_children[next_count].max_key =
                mut_children[group_end - 1].max_key;
            mut_next_children[next_count].bytenr = logical;
            mut_next_children[next_count].generation = generation;
            next_count++;
            blocks++;
            i = group_end;
        }
        memcpy(mut_children, mut_next_children, next_count * sizeof(mut_child_t));
        child_count = next_count;
        root_level++;
    }

    *root_out = mut_children[0].bytenr;
    *level_out = root_level;
    if (blocks_out) *blocks_out = blocks;
    return 0;
}

static int rebuild_tree(uint64_t owner, uint64_t generation,
                        const mut_item_t* items, uint32_t count,
                        const uint8_t* data, uint64_t* root_out,
                        uint8_t* level_out, uint32_t* blocks_out) {
    return rebuild_tree_ex(owner, generation, items, count, data, root_out,
                           level_out, blocks_out, 0);
}

/* ------------------------------------------------------------------ */
/* Root item, superblock and journal commit                            */
/* ------------------------------------------------------------------ */

static int update_root_item_for(mut_item_t* items, uint32_t count,
                                uint8_t* data, uint32_t* data_used,
                                uint64_t objectid, uint64_t tree_root,
                                uint8_t tree_level, uint32_t tree_blocks,
                                uint64_t generation) {
    btrfs_key_t key = { .objectid = objectid,
                        .type = BTRFS_ROOT_ITEM, .offset = 0 };
    int idx = item_find(items, count, &key);
    if (idx < 0) {
        serial_printf("[btrfs] mutate: root item %llu is missing\n",
                      (unsigned long long)objectid);
        return -1;
    }
    if (items[idx].size < 239 || items[idx].size > 512) {
        serial_printf("[btrfs] mutate: unexpected root item size %u\n",
                      items[idx].size);
        return -1;
    }

    uint8_t buf[512];
    memcpy(buf, data + items[idx].offset, items[idx].size);

    uint64_t value = generation;
    memcpy(buf + 160, &value, 8);           /* generation */
    value = tree_root;
    memcpy(buf + 176, &value, 8);           /* bytenr */
    value = (uint64_t)tree_blocks * BTRFS_NODE_SIZE;
    memcpy(buf + 192, &value, 8);           /* bytes_used */
    buf[238] = tree_level;                  /* level */
    value = generation;
    memcpy(buf + 239, &value, 8);           /* generation_v2 */

    return replace_item(items, (uint32_t)idx, buf, items[idx].size,
                        data, data_used);
}

static int write_superblock(uint64_t root, uint8_t root_level,
                            uint64_t generation) {
    uint32_t lba = (uint32_t)(BTRFS_SUPER_INFO_OFFSET / 512);
    for (uint32_t i = 0; i < BTRFS_SUPER_INFO_SIZE / 512; i++) {
        if (block_cache_read(btrfs_fs.device, lba + i,
                             mut_sb_buf + i * 512) != 512) {
            return -1;
        }
    }

    /* Build the new image without touching the live superblock: a failure
     * before the journal commit point must leave the mounted state unchanged. */
    btrfs_superblock_t sb = btrfs_fs.sb;
    sb.generation = generation;
    sb.root = root;
    sb.root_level = root_level;
    sb.bytes_used = btrfs_alloc_bytes_used();

    /* The packed prefix covers every field the read path uses; the system
     * chunk array and the other trailing fields are preserved from disk. */
    memcpy(mut_sb_buf, &sb, sizeof(sb));
    memset(mut_sb_buf, 0, BTRFS_CSUM_SIZE);
    blake2b(mut_sb_buf, BTRFS_CSUM_SIZE,
            mut_sb_buf + BTRFS_CSUM_SIZE,
            BTRFS_SUPER_INFO_SIZE - BTRFS_CSUM_SIZE);

    return btrfs_journal_add(BTRFS_SUPER_INFO_OFFSET, mut_sb_buf,
                             BTRFS_SUPER_INFO_SIZE);
}

static int journal_allocator_state(void) {
    uint8_t buf[BTRFS_ALLOC_STATE_SIZE];
    if (btrfs_alloc_serialize(buf) != 0) return -1;
    uint64_t physical = 0;
    if (btrfs_map_logical(BTRFS_ALLOC_STATE_OFFSET, &physical) != 0) return -1;
    return btrfs_journal_add(physical, buf, BTRFS_ALLOC_STATE_SIZE);
}

static int free_inode_extents(uint64_t inode, const mut_item_t* items,
                              uint32_t count, const uint8_t* data) {
    for (uint32_t i = 0; i < count; i++) {
        if (items[i].key.objectid != inode ||
            items[i].key.type != BTRFS_EXTENT_DATA) {
            continue;
        }
        if (items[i].size < sizeof(btrfs_extent_data_t)) continue;

        btrfs_extent_data_t extent;
        memcpy(&extent, data + items[i].offset, sizeof(extent));
        if ((extent.type != BTRFS_FILE_EXTENT_REG &&
             extent.type != BTRFS_FILE_EXTENT_PREALLOC) ||
            extent.disk_bytenr == 0) {
            continue;
        }
        uint64_t bytes = extent.disk_num_bytes;
        if (bytes == 0) continue;
        if (mut_free_range_count >= MUT_MAX_FREE_RANGES) {
            serial_puts("[btrfs] mutate: too many freed data ranges\n");
            return -1;
        }
        mut_free_ranges[mut_free_range_count].start = extent.disk_bytenr;
        mut_free_ranges[mut_free_range_count].end = extent.disk_bytenr + bytes;
        mut_free_range_count++;
        for (uint64_t off = 0; off + BTRFS_NODE_SIZE <= bytes;
             off += BTRFS_NODE_SIZE) {
            if (btrfs_alloc_free(extent.disk_bytenr + off) != 0) return -1;
        }
    }
    return 0;
}

static void sort_free_ranges(void) {
    for (uint32_t i = 1; i < mut_free_range_count; i++) {
        mut_range_t range = mut_free_ranges[i];
        uint32_t j = i;
        while (j > 0 && mut_free_ranges[j - 1].start > range.start) {
            mut_free_ranges[j] = mut_free_ranges[j - 1];
            j--;
        }
        mut_free_ranges[j] = range;
    }

    uint32_t out = 0;
    for (uint32_t i = 0; i < mut_free_range_count; i++) {
        if (out > 0 &&
            mut_free_ranges[i].start <= mut_free_ranges[out - 1].end) {
            if (mut_free_ranges[i].end > mut_free_ranges[out - 1].end) {
                mut_free_ranges[out - 1].end = mut_free_ranges[i].end;
            }
        } else {
            mut_free_ranges[out++] = mut_free_ranges[i];
        }
    }
    mut_free_range_count = out;
}

static int append_csum_range(mut_item_t* items, uint32_t* count, uint8_t* data,
                             uint32_t* data_used, uint64_t start, uint64_t end,
                             const uint8_t* payload, uint64_t payload_base,
                             uint64_t payload_len) {
    if (end <= start) return 0;
    /* A checksum item covers whole sectors: one 32-byte digest per 4 KiB. */
    if (((start - payload_base) % BTRFS_SECTOR_SIZE) != 0 ||
        ((end - start) % BTRFS_SECTOR_SIZE) != 0) {
        return -1;
    }
    uint64_t digest_offset =
        ((start - payload_base) / BTRFS_SECTOR_SIZE) * BTRFS_CSUM_SIZE;
    uint64_t digest_len =
        ((end - start) / BTRFS_SECTOR_SIZE) * BTRFS_CSUM_SIZE;
    if (digest_offset + digest_len > payload_len) return -1;
    if (digest_len > MUT_ITEM_DATA_MAX - *data_used) return -1;
    if (*count >= MUT_MAX_ITEMS) return -1;

    uint32_t offset = *data_used;
    memcpy(data + offset, payload + digest_offset, (uint32_t)digest_len);
    *data_used += (uint32_t)digest_len;

    mut_item_t* item = &items[*count];
    item->key.objectid = start;
    item->key.type = BTRFS_EXTENT_CSUM;
    item->key.offset = end - start;
    item->size = (uint32_t)digest_len;
    item->offset = offset;
    (*count)++;
    return 0;
}

/* Remove the released data ranges from every checksum item, splitting items
 * that are only partially covered. `items`/`data` already hold the collected
 * checksum tree, so this rewrites the tree image in place. */
static int prune_csum_items(mut_item_t* items, uint32_t* count, uint8_t* data,
                            uint32_t* data_used) {
    if (mut_free_range_count == 0) return 0;

    static mut_item_t kept[MUT_MAX_ITEMS];
    uint32_t kept_count = 0;

    for (uint32_t i = 0; i < *count; i++) {
        if (items[i].key.type != BTRFS_EXTENT_CSUM ||
            items[i].key.offset == 0) {
            if (kept_count >= MUT_MAX_ITEMS) return -1;
            kept[kept_count++] = items[i];
            continue;
        }

        uint64_t base = items[i].key.objectid;
        uint64_t end = base + items[i].key.offset;
        const uint8_t* payload = data + items[i].offset;
        uint64_t cur = base;

        for (uint32_t r = 0; r < mut_free_range_count; r++) {
            uint64_t range_start = mut_free_ranges[r].start;
            uint64_t range_end = mut_free_ranges[r].end;
            if (range_end <= cur || range_start >= end) continue;
            if (range_start > cur) {
                uint64_t stop = range_start < end ? range_start : end;
                if (append_csum_range(kept, &kept_count, data, data_used,
                                      cur, stop, payload, base,
                                      items[i].size) != 0) {
                    return -1;
                }
            }
            if (range_end > cur) cur = range_end;
            if (cur >= end) break;
        }
        if (cur < end) {
            if (append_csum_range(kept, &kept_count, data, data_used,
                                  cur, end, payload, base,
                                  items[i].size) != 0) {
                return -1;
            }
        }
    }

    for (uint32_t i = 0; i < kept_count; i++) items[i] = kept[i];
    *count = kept_count;
    return 0;
}

int btrfs_mutate_commit(uint64_t generation,
                        const btrfs_change_t* fs_changes, int nfs_changes,
                        const btrfs_change_t* csum_changes, int ncsum_changes,
                        uint64_t free_inode, int apply_commit) {
    uint32_t count = 0;
    uint32_t data_used = 0;

    mut_old_count = 0;
    mut_free_range_count = 0;

    if (collect_tree(btrfs_fs.fs_root, mut_items, &count, mut_data,
                     &data_used) != 0) {
        return -1;
    }
    if (free_inode != 0 &&
        free_inode_extents(free_inode, mut_items, count, mut_data) != 0) {
        return -1;
    }
    sort_free_ranges();
    if (apply_changes(mut_items, &count, mut_data, &data_used, fs_changes,
                      nfs_changes) != 0) {
        return -1;
    }

    uint64_t new_fs_root = 0;
    uint8_t new_fs_level = 0;
    uint32_t fs_blocks = 0;
    if (rebuild_tree(BTRFS_FS_TREE_OBJECTID, generation, mut_items, count,
                     mut_data, &new_fs_root, &new_fs_level, &fs_blocks) != 0) {
        return -1;
    }
    free_old_blocks();

    /* Checksum tree: prune the ranges released by free_inode_extents(), then
     * apply the caller's additions. Metadata-only transactions leave it
     * untouched. */
    uint64_t new_csum_root = btrfs_fs.csum_root;
    uint8_t new_csum_level = btrfs_fs.csum_root_level;
    uint32_t csum_blocks = 0;
    int touch_csum = (ncsum_changes > 0 || mut_free_range_count > 0);
    if (touch_csum) {
        mut_old_count = 0;
        if (collect_tree(btrfs_fs.csum_root, mut_items, &count, mut_data,
                         &data_used) != 0) {
            return -1;
        }
        if (prune_csum_items(mut_items, &count, mut_data, &data_used) != 0) {
            return -1;
        }
        if (apply_changes(mut_items, &count, mut_data, &data_used,
                          csum_changes, ncsum_changes) != 0) {
            return -1;
        }
        if (rebuild_tree_ex(BTRFS_CSUM_TREE_OBJECTID, generation, mut_items,
                            count, mut_data, &new_csum_root, &new_csum_level,
                            &csum_blocks, 1) != 0) {
            return -1;
        }
        free_old_blocks();
    }

    /* Root tree: point the FS root item (and, when touched, the checksum root
     * item) at the new trees, then rebuild the root tree itself. */
    mut_old_count = 0;
    if (collect_tree(btrfs_fs.sb.root, mut_items, &count, mut_data,
                     &data_used) != 0) {
        return -1;
    }
    if (update_root_item_for(mut_items, count, mut_data, &data_used,
                             BTRFS_FS_TREE_OBJECTID, new_fs_root, new_fs_level,
                             fs_blocks, generation) != 0) {
        return -1;
    }
    if (touch_csum) {
        if (update_root_item_for(mut_items, count, mut_data, &data_used,
                                 BTRFS_CSUM_TREE_OBJECTID, new_csum_root,
                                 new_csum_level, csum_blocks,
                                 generation) != 0) {
            return -1;
        }
    }

    uint64_t new_root = 0;
    uint8_t new_root_level = 0;
    if (rebuild_tree(BTRFS_ROOT_TREE_OBJECTID, generation, mut_items, count,
                     mut_data, &new_root, &new_root_level, NULL) != 0) {
        return -1;
    }
    free_old_blocks();

    if (btrfs_alloc_prepare_commit() != 0) return -1;
    if (write_superblock(new_root, new_root_level, generation) != 0) return -1;
    if (journal_allocator_state() != 0) return -1;

    int commit_rc;
    if (apply_commit == 1) {
        commit_rc = btrfs_journal_commit();
    } else if (apply_commit == 0) {
#if (defined(BTRFS_TRANS_TEST) && BTRFS_TRANS_TEST) || \
    (defined(BTRFS_DATA_TEST) && BTRFS_DATA_TEST) || \
    (defined(STORAGE_CRASH_TEST) && STORAGE_CRASH_TEST)
        commit_rc = btrfs_journal_commit_test(0);
#else
        serial_puts("[btrfs] mutate: commit-without-apply is test-only\n");
        commit_rc = -1;
#endif
    } else {
#if defined(STORAGE_CRASH_TEST) && STORAGE_CRASH_TEST
        /* S4: write the entries, then stop before the COMMITTED header. */
        commit_rc = btrfs_journal_crash_commit(apply_commit);
#else
        serial_puts("[btrfs] mutate: unknown commit mode is test-only\n");
        commit_rc = -1;
#endif
    }
    if (commit_rc != 0) {
        /* If the COMMITTED header is durable the disk state is committed and
         * will replay on the next mount; keep the allocator in sync instead of
         * rolling it back to a state that no longer matches the journal. */
        if (btrfs_journal_state() == BTRFS_JOURNAL_STATE_COMMITTED) {
            btrfs_alloc_finish();
        }
        return -1;
    }
    btrfs_alloc_finish();

    if (apply_commit == 0) {
        /* Durable in the journal, but the on-disk tree still describes the
         * previous state. Leave the mounted view unchanged. */
        serial_printf("[btrfs] mutate: committed generation=%llu without "
                      "applying (crash point)\n",
                      (unsigned long long)generation);
        return 0;
    }

    btrfs_fs.fs_root = new_fs_root;
    btrfs_fs.fs_root_level = new_fs_level;
    if (touch_csum) {
        btrfs_fs.csum_root = new_csum_root;
        btrfs_fs.csum_root_level = new_csum_level;
    }
    btrfs_fs.sb.root = new_root;
    btrfs_fs.sb.root_level = new_root_level;
    btrfs_fs.generation = generation;
    btrfs_fs.sb.generation = generation;
    btrfs_fs.sb.bytes_used = btrfs_alloc_bytes_used();
    memcpy(btrfs_fs.sb.checksum, mut_sb_buf, BTRFS_CSUM_SIZE);
    btrfs_tree_cache_reset();

    serial_printf("[btrfs] mutate: committed generation=%llu fs_root=%llx "
                  "csum_root=%llx root=%llx\n",
                  (unsigned long long)generation,
                  (unsigned long long)new_fs_root,
                  (unsigned long long)new_csum_root,
                  (unsigned long long)new_root);
    return 0;
}


/* ------------------------------------------------------------------ */
/* Path and payload helpers                                            */
/* ------------------------------------------------------------------ */

static int split_parent(const char* path, char* parent, size_t parent_size,
                        char* name, size_t name_size) {
    if (!path || !parent || !name) return -1;
    const char* mount = btrfs_fs.mount_path;
    size_t mount_len = strlen(mount);
    if (strncmp(path, mount, mount_len) != 0) return -1;

    const char* p = path + mount_len;
    if (*p != '/') return -1;

    const char* last = NULL;
    for (const char* q = p; *q; q++) {
        if (*q == '/') last = q;
    }
    if (!last) return -1;

    size_t name_len = strlen(last + 1);
    if (name_len == 0 || name_len > MUT_MAX_NAME) return -1;
    if (strcmp(last + 1, ".") == 0 || strcmp(last + 1, "..") == 0) return -1;

    size_t parent_len = (size_t)(last - path);
    if (parent_len >= parent_size || name_len >= name_size) return -1;
    if (parent_len == 0) {
        if (mount_len >= parent_size) return -1;
        memcpy(parent, mount, mount_len);
        parent[mount_len] = '\0';
    } else {
        memcpy(parent, path, parent_len);
        parent[parent_len] = '\0';
    }
    memcpy(name, last + 1, name_len + 1);
    return 0;
}

static int make_inode_item(uint8_t* buf, uint32_t capacity, uint64_t generation,
                           uint64_t size, uint32_t mode, uint32_t nlink) {
    if (capacity < 160) return -1;
    memset(buf, 0, 160);
    memcpy(buf + 0x00, &generation, 8);   /* generation */
    memcpy(buf + 0x08, &generation, 8);   /* transid */
    memcpy(buf + 0x10, &size, 8);         /* size */
    memcpy(buf + 0x18, &size, 8);         /* nbytes */
    memcpy(buf + 0x28, &nlink, 4);        /* nlink */
    memcpy(buf + 0x34, &mode, 4);         /* mode */

    uint64_t now = timer_get_seconds();
    for (int off = 0x70; off <= 0x94; off += 12) {
        memcpy(buf + off, &now, 8);
    }
    return 0;
}

static int make_dir_item(uint8_t* buf, uint32_t capacity, uint64_t child_ino,
                         const char* name, uint8_t type, uint64_t generation,
                         uint32_t* size_out) {
    size_t name_len = strlen(name);
    uint32_t total = (uint32_t)sizeof(btrfs_dir_item_t) + (uint32_t)name_len;
    if (name_len > MUT_MAX_NAME || total > capacity) return -1;

    memset(buf, 0, total);
    btrfs_dir_item_t* item = (btrfs_dir_item_t*)buf;
    item->location.objectid = child_ino;
    item->location.type = BTRFS_INODE_ITEM;
    item->location.offset = 0;
    item->transid = generation;
    item->data_len = 0;
    item->name_len = (uint16_t)name_len;
    item->type = type;
    memcpy(buf + sizeof(btrfs_dir_item_t), name, name_len);
    *size_out = total;
    return 0;
}

static int make_inode_ref(uint8_t* buf, uint32_t capacity, uint64_t index,
                          const char* name, uint32_t* size_out) {
    size_t name_len = strlen(name);
    uint32_t total = 8 + 2 + (uint32_t)name_len;
    if (name_len > MUT_MAX_NAME || total > capacity) return -1;

    memset(buf, 0, total);
    memcpy(buf, &index, 8);
    uint16_t len16 = (uint16_t)name_len;
    memcpy(buf + 8, &len16, 2);
    memcpy(buf + 10, name, name_len);
    *size_out = total;
    return 0;
}

static int find_inode_payload(const mut_item_t* items, uint32_t count,
                              const uint8_t* data, uint64_t inode,
                              uint8_t* out, uint32_t* size_out) {
    btrfs_key_t key = { .objectid = inode, .type = BTRFS_INODE_ITEM,
                        .offset = 0 };
    int idx = item_find(items, count, &key);
    if (idx < 0) return -1;
    if (items[idx].size > *size_out) return -1;
    memcpy(out, data + items[idx].offset, items[idx].size);
    *size_out = items[idx].size;
    return 0;
}

static int find_dir_index_key(const mut_item_t* items, uint32_t count,
                              const uint8_t* data, uint64_t dir_inode,
                              const char* name, btrfs_key_t* key_out) {
    size_t name_len = strlen(name);
    for (uint32_t i = 0; i < count; i++) {
        if (items[i].key.objectid != dir_inode ||
            items[i].key.type != BTRFS_DIR_INDEX) {
            continue;
        }
        if (items[i].size < sizeof(btrfs_dir_item_t)) continue;
        btrfs_dir_item_t item;
        memcpy(&item, data + items[i].offset, sizeof(item));
        if (item.name_len != name_len) continue;
        if (items[i].size < sizeof(btrfs_dir_item_t) + name_len) continue;
        if (memcmp(data + items[i].offset + sizeof(btrfs_dir_item_t),
                   name, name_len) == 0) {
            *key_out = items[i].key;
            return 0;
        }
    }
    return -1;
}

static int directory_is_empty(uint64_t dir_inode, const mut_item_t* items,
                              uint32_t count) {
    for (uint32_t i = 0; i < count; i++) {
        if (items[i].key.objectid == dir_inode &&
            items[i].key.type == BTRFS_DIR_ITEM) {
            return 0;
        }
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/* High-level operations                                               */
/* ------------------------------------------------------------------ */

int btrfs_create(const char* path, uint32_t mode) {
    if (!btrfs_fs.mounted || !btrfs_fs.writable || !path) return -1;
    if ((mode & 0xF000) == 0) mode |= VFS_TYPE_FILE;

    char parent[256];
    char name[256];
    if (split_parent(path, parent, sizeof(parent), name, sizeof(name)) != 0) {
        return -1;
    }

    uint64_t parent_ino = 0;
    if (btrfs_resolve_path(parent, &parent_ino) != 0) return -1;

    uint64_t existing = 0;
    if (btrfs_dir_lookup(parent_ino, name, &existing, &mut_leaf) == 0) {
        serial_printf("[btrfs] create: %s already exists\n", path);
        return -1;
    }

    if (btrfs_journal_begin() != 0) return -1;
    if (btrfs_alloc_snapshot() != 0) {
        btrfs_journal_abort();
        return -1;
    }

    uint64_t generation = btrfs_fs.generation + 1;
    uint64_t inode = btrfs_alloc_next_inode();
    uint64_t index = btrfs_alloc_next_dir_index();
    int is_dir = ((mode & 0xF000) == VFS_TYPE_DIR);

    uint8_t inode_buf[160];
    uint8_t dir_buf[512];
    uint8_t ref_buf[512];
    uint8_t parent_buf[256];
    uint32_t dir_size = 0;
    uint32_t ref_size = 0;
    uint32_t parent_size = sizeof(parent_buf);

    if (make_inode_item(inode_buf, sizeof(inode_buf), generation, 0, mode,
                        is_dir ? 2 : 1) != 0 ||
        make_dir_item(dir_buf, sizeof(dir_buf), inode, name,
                      is_dir ? BTRFS_FT_DIR : BTRFS_FT_REG_FILE, generation,
                      &dir_size) != 0 ||
        make_inode_ref(ref_buf, sizeof(ref_buf), index, name, &ref_size) != 0) {
        btrfs_journal_abort();
        btrfs_alloc_rollback();
        return -1;
    }

    /* Collect the current tree once to update the parent inode item. The
     * commit path collects it again; the scan is cheap and bounded. */
    uint32_t scan_count = 0;
    uint32_t scan_data = 0;
    mut_old_count = 0;
    if (collect_tree(btrfs_fs.fs_root, mut_items, &scan_count, mut_data,
                     &scan_data) != 0 ||
        find_inode_payload(mut_items, scan_count, mut_data, parent_ino,
                           parent_buf, &parent_size) != 0) {
        btrfs_journal_abort();
        btrfs_alloc_rollback();
        return -1;
    }
    memcpy(parent_buf + 0x08, &generation, 8);  /* transid */
    memcpy(parent_buf + 0x48, &index, 8);       /* sequence */
    if (is_dir) {
        uint32_t nlink = 0;
        memcpy(&nlink, parent_buf + 0x28, 4);
        nlink++;
        memcpy(parent_buf + 0x28, &nlink, 4);
    }

    mut_change_t changes[MUT_MAX_CHANGES];
    int nc = 0;
    changes[nc++] = (mut_change_t){ { inode, BTRFS_INODE_ITEM, 0 },
                                    inode_buf, sizeof(inode_buf), 0 };
    changes[nc++] = (mut_change_t){ { parent_ino, BTRFS_DIR_ITEM,
                                      crc32c_name(name) },
                                    dir_buf, dir_size, 0 };
    changes[nc++] = (mut_change_t){ { parent_ino, BTRFS_DIR_INDEX, index },
                                    dir_buf, dir_size, 0 };
    changes[nc++] = (mut_change_t){ { inode, BTRFS_INODE_REF, parent_ino },
                                    ref_buf, ref_size, 0 };
    changes[nc++] = (mut_change_t){ { parent_ino, BTRFS_INODE_ITEM, 0 },
                                    parent_buf, parent_size, 0 };

    if (btrfs_mutate_commit(generation, changes, nc, NULL, 0, 0, 1) != 0) {
        btrfs_journal_abort();
        btrfs_alloc_rollback();
        return -1;
    }
    serial_printf("[btrfs] create: %s inode=%llu\n", path,
                  (unsigned long long)inode);
    return 0;
}

int btrfs_mkdir(const char* path, uint32_t mode) {
    if ((mode & 0xF000) == 0) mode |= VFS_TYPE_DIR;
    mode = VFS_TYPE_DIR | (mode & 0777);
    return btrfs_create(path, mode);
}

int btrfs_unlink(const char* path) {
    if (!btrfs_fs.mounted || !btrfs_fs.writable || !path) return -1;

    char parent[256];
    char name[256];
    if (split_parent(path, parent, sizeof(parent), name, sizeof(name)) != 0) {
        return -1;
    }

    uint64_t parent_ino = 0;
    uint64_t inode = 0;
    if (btrfs_resolve_path(parent, &parent_ino) != 0 ||
        btrfs_dir_lookup(parent_ino, name, &inode, &mut_leaf) != 0) {
        return -1;
    }

    btrfs_inode_item_t ino;
    if (btrfs_read_inode(inode, &ino) != 0) return -1;
    if ((ino.mode & 0xF000) == VFS_TYPE_DIR) {
        serial_printf("[btrfs] unlink: %s is a directory\n", path);
        return -1;
    }

    if (btrfs_journal_begin() != 0) return -1;
    if (btrfs_alloc_snapshot() != 0) {
        btrfs_journal_abort();
        return -1;
    }

    uint64_t generation = btrfs_fs.generation + 1;

    uint32_t scan_count = 0;
    uint32_t scan_data = 0;
    mut_old_count = 0;
    if (collect_tree(btrfs_fs.fs_root, mut_items, &scan_count, mut_data,
                     &scan_data) != 0) {
        btrfs_journal_abort();
        btrfs_alloc_rollback();
        return -1;
    }

    btrfs_key_t index_key;
    int have_index = (find_dir_index_key(mut_items, scan_count, mut_data,
                                         parent_ino, name, &index_key) == 0);

    uint8_t parent_buf[256];
    uint32_t parent_size = sizeof(parent_buf);
    if (find_inode_payload(mut_items, scan_count, mut_data, parent_ino,
                           parent_buf, &parent_size) != 0) {
        btrfs_journal_abort();
        btrfs_alloc_rollback();
        return -1;
    }
    memcpy(parent_buf + 0x08, &generation, 8);

    mut_change_t changes[MUT_MAX_CHANGES];
    int nc = 0;
    changes[nc++] = (mut_change_t){ { parent_ino, BTRFS_DIR_ITEM,
                                      crc32c_name(name) }, 0, 0, 1 };
    if (have_index) {
        changes[nc++] = (mut_change_t){ index_key, 0, 0, 1 };
    }
    changes[nc++] = (mut_change_t){ { inode, BTRFS_INODE_ITEM, 0 }, 0, 0, 1 };
    changes[nc++] = (mut_change_t){ { inode, BTRFS_INODE_REF, parent_ino },
                                    0, 0, 1 };
    changes[nc++] = (mut_change_t){ { parent_ino, BTRFS_INODE_ITEM, 0 },
                                    parent_buf, parent_size, 0 };

    /* Delete every extent item for the inode. The commit path frees the data
     * blocks before applying these deletions. */
    for (uint32_t i = 0; i < scan_count; i++) {
        if (mut_items[i].key.objectid == inode &&
            mut_items[i].key.type == BTRFS_EXTENT_DATA) {
            if (nc >= MUT_MAX_CHANGES) {
                serial_puts("[btrfs] unlink: too many extents for one "
                            "transaction\n");
                btrfs_journal_abort();
                btrfs_alloc_rollback();
                return -1;
            }
            changes[nc++] = (mut_change_t){ mut_items[i].key, 0, 0, 1 };
        }
    }

    if (btrfs_mutate_commit(generation, changes, nc, NULL, 0, inode, 1) != 0) {
        btrfs_journal_abort();
        btrfs_alloc_rollback();
        return -1;
    }
    serial_printf("[btrfs] unlink: %s inode=%llu\n", path,
                  (unsigned long long)inode);
    return 0;
}

int btrfs_rmdir(const char* path) {
    if (!btrfs_fs.mounted || !btrfs_fs.writable || !path) return -1;

    char parent[256];
    char name[256];
    if (split_parent(path, parent, sizeof(parent), name, sizeof(name)) != 0) {
        return -1;
    }

    uint64_t parent_ino = 0;
    uint64_t inode = 0;
    if (btrfs_resolve_path(parent, &parent_ino) != 0 ||
        btrfs_dir_lookup(parent_ino, name, &inode, &mut_leaf) != 0) {
        return -1;
    }

    btrfs_inode_item_t ino;
    if (btrfs_read_inode(inode, &ino) != 0) return -1;
    if ((ino.mode & 0xF000) != VFS_TYPE_DIR) {
        serial_printf("[btrfs] rmdir: %s is not a directory\n", path);
        return -1;
    }

    if (btrfs_journal_begin() != 0) return -1;
    if (btrfs_alloc_snapshot() != 0) {
        btrfs_journal_abort();
        return -1;
    }

    uint64_t generation = btrfs_fs.generation + 1;

    uint32_t scan_count = 0;
    uint32_t scan_data = 0;
    mut_old_count = 0;
    if (collect_tree(btrfs_fs.fs_root, mut_items, &scan_count, mut_data,
                     &scan_data) != 0 ||
        !directory_is_empty(inode, mut_items, scan_count)) {
        serial_printf("[btrfs] rmdir: %s is not empty\n", path);
        btrfs_journal_abort();
        btrfs_alloc_rollback();
        return -1;
    }

    btrfs_key_t index_key;
    int have_index = (find_dir_index_key(mut_items, scan_count, mut_data,
                                         parent_ino, name, &index_key) == 0);

    uint8_t parent_buf[256];
    uint32_t parent_size = sizeof(parent_buf);
    if (find_inode_payload(mut_items, scan_count, mut_data, parent_ino,
                           parent_buf, &parent_size) != 0) {
        btrfs_journal_abort();
        btrfs_alloc_rollback();
        return -1;
    }
    memcpy(parent_buf + 0x08, &generation, 8);
    uint32_t nlink = 0;
    memcpy(&nlink, parent_buf + 0x28, 4);
    if (nlink > 0) nlink--;
    memcpy(parent_buf + 0x28, &nlink, 4);

    mut_change_t changes[MUT_MAX_CHANGES];
    int nc = 0;
    changes[nc++] = (mut_change_t){ { parent_ino, BTRFS_DIR_ITEM,
                                      crc32c_name(name) }, 0, 0, 1 };
    if (have_index) {
        changes[nc++] = (mut_change_t){ index_key, 0, 0, 1 };
    }
    changes[nc++] = (mut_change_t){ { inode, BTRFS_INODE_ITEM, 0 }, 0, 0, 1 };
    changes[nc++] = (mut_change_t){ { inode, BTRFS_INODE_REF, parent_ino },
                                    0, 0, 1 };
    changes[nc++] = (mut_change_t){ { parent_ino, BTRFS_INODE_ITEM, 0 },
                                    parent_buf, parent_size, 0 };

    if (btrfs_mutate_commit(generation, changes, nc, NULL, 0, 0, 1) != 0) {
        btrfs_journal_abort();
        btrfs_alloc_rollback();
        return -1;
    }
    serial_printf("[btrfs] rmdir: %s inode=%llu\n", path,
                  (unsigned long long)inode);
    return 0;
}

int btrfs_rename(const char* old_path, const char* new_path) {
    if (!btrfs_fs.mounted || !btrfs_fs.writable || !old_path || !new_path) {
        return -1;
    }

    char old_parent[256];
    char old_name[256];
    char new_parent[256];
    char new_name[256];
    if (split_parent(old_path, old_parent, sizeof(old_parent), old_name,
                     sizeof(old_name)) != 0 ||
        split_parent(new_path, new_parent, sizeof(new_parent), new_name,
                     sizeof(new_name)) != 0) {
        return -1;
    }

    uint64_t old_parent_ino = 0;
    uint64_t new_parent_ino = 0;
    uint64_t inode = 0;
    if (btrfs_resolve_path(old_parent, &old_parent_ino) != 0 ||
        btrfs_resolve_path(new_parent, &new_parent_ino) != 0 ||
        btrfs_dir_lookup(old_parent_ino, old_name, &inode, &mut_leaf) != 0) {
        return -1;
    }

    uint64_t existing = 0;
    if (btrfs_dir_lookup(new_parent_ino, new_name, &existing, &mut_leaf) == 0) {
        serial_printf("[btrfs] rename: %s already exists\n", new_path);
        return -1;
    }

    btrfs_inode_item_t ino;
    if (btrfs_read_inode(inode, &ino) != 0) return -1;
    int is_dir = ((ino.mode & 0xF000) == VFS_TYPE_DIR);

    if (btrfs_journal_begin() != 0) return -1;
    if (btrfs_alloc_snapshot() != 0) {
        btrfs_journal_abort();
        return -1;
    }

    uint64_t generation = btrfs_fs.generation + 1;
    uint64_t index = btrfs_alloc_next_dir_index();

    uint32_t scan_count = 0;
    uint32_t scan_data = 0;
    mut_old_count = 0;
    if (collect_tree(btrfs_fs.fs_root, mut_items, &scan_count, mut_data,
                     &scan_data) != 0) {
        btrfs_journal_abort();
        btrfs_alloc_rollback();
        return -1;
    }

    btrfs_key_t old_index_key;
    int have_old_index = (find_dir_index_key(mut_items, scan_count, mut_data,
                                             old_parent_ino, old_name,
                                             &old_index_key) == 0);

    uint8_t dir_buf[512];
    uint8_t ref_buf[512];
    uint32_t dir_size = 0;
    uint32_t ref_size = 0;
    if (make_dir_item(dir_buf, sizeof(dir_buf), inode, new_name,
                      is_dir ? BTRFS_FT_DIR : BTRFS_FT_REG_FILE, generation,
                      &dir_size) != 0 ||
        make_inode_ref(ref_buf, sizeof(ref_buf), index, new_name,
                       &ref_size) != 0) {
        btrfs_journal_abort();
        btrfs_alloc_rollback();
        return -1;
    }

    uint8_t old_parent_buf[256];
    uint32_t old_parent_size = sizeof(old_parent_buf);
    if (find_inode_payload(mut_items, scan_count, mut_data, old_parent_ino,
                           old_parent_buf, &old_parent_size) != 0) {
        btrfs_journal_abort();
        btrfs_alloc_rollback();
        return -1;
    }
    memcpy(old_parent_buf + 0x08, &generation, 8);
    if (is_dir && old_parent_ino != new_parent_ino) {
        uint32_t nlink = 0;
        memcpy(&nlink, old_parent_buf + 0x28, 4);
        if (nlink > 0) nlink--;
        memcpy(old_parent_buf + 0x28, &nlink, 4);
    }

    mut_change_t changes[MUT_MAX_CHANGES];
    int nc = 0;
    changes[nc++] = (mut_change_t){ { old_parent_ino, BTRFS_DIR_ITEM,
                                      crc32c_name(old_name) }, 0, 0, 1 };
    if (have_old_index) {
        changes[nc++] = (mut_change_t){ old_index_key, 0, 0, 1 };
    }
    changes[nc++] = (mut_change_t){ { new_parent_ino, BTRFS_DIR_ITEM,
                                      crc32c_name(new_name) },
                                    dir_buf, dir_size, 0 };
    changes[nc++] = (mut_change_t){ { new_parent_ino, BTRFS_DIR_INDEX, index },
                                    dir_buf, dir_size, 0 };

    if (old_parent_ino == new_parent_ino) {
        /* Same key: replace the payload with the new name/index. */
        changes[nc++] = (mut_change_t){ { inode, BTRFS_INODE_REF,
                                          old_parent_ino },
                                        ref_buf, ref_size, 0 };
    } else {
        changes[nc++] = (mut_change_t){ { inode, BTRFS_INODE_REF,
                                          old_parent_ino }, 0, 0, 1 };
        changes[nc++] = (mut_change_t){ { inode, BTRFS_INODE_REF,
                                          new_parent_ino },
                                        ref_buf, ref_size, 0 };
    }

    uint8_t inode_buf[256];
    uint32_t inode_size = sizeof(inode_buf);
    if (find_inode_payload(mut_items, scan_count, mut_data, inode, inode_buf,
                           &inode_size) != 0) {
        btrfs_journal_abort();
        btrfs_alloc_rollback();
        return -1;
    }
    memcpy(inode_buf + 0x08, &generation, 8);
    changes[nc++] = (mut_change_t){ { inode, BTRFS_INODE_ITEM, 0 },
                                    inode_buf, inode_size, 0 };

    changes[nc++] = (mut_change_t){ { old_parent_ino, BTRFS_INODE_ITEM, 0 },
                                    old_parent_buf, old_parent_size, 0 };

    if (new_parent_ino != old_parent_ino) {
        uint8_t new_parent_buf[256];
        uint32_t new_parent_size = sizeof(new_parent_buf);
        if (find_inode_payload(mut_items, scan_count, mut_data, new_parent_ino,
                               new_parent_buf, &new_parent_size) != 0) {
            btrfs_journal_abort();
            btrfs_alloc_rollback();
            return -1;
        }
        memcpy(new_parent_buf + 0x08, &generation, 8);
        memcpy(new_parent_buf + 0x48, &index, 8);
        if (is_dir) {
            uint32_t nlink = 0;
            memcpy(&nlink, new_parent_buf + 0x28, 4);
            nlink++;
            memcpy(new_parent_buf + 0x28, &nlink, 4);
        }
        changes[nc++] = (mut_change_t){ { new_parent_ino, BTRFS_INODE_ITEM, 0 },
                                        new_parent_buf, new_parent_size, 0 };
    } else {
        memcpy(old_parent_buf + 0x48, &index, 8);
        /* The parent inode change was already added above; re-add it so the
         * updated sequence wins over the first copy. */
        changes[nc++] = (mut_change_t){ { old_parent_ino, BTRFS_INODE_ITEM, 0 },
                                        old_parent_buf, old_parent_size, 0 };
    }

    if (btrfs_mutate_commit(generation, changes, nc, NULL, 0, 0, 1) != 0) {
        btrfs_journal_abort();
        btrfs_alloc_rollback();
        return -1;
    }
    serial_printf("[btrfs] rename: %s -> %s inode=%llu\n", old_path, new_path,
                  (unsigned long long)inode);
    return 0;
}
