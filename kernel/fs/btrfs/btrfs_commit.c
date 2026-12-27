/*
 * NovaT_OS Btrfs A2b transaction engine.
 *
 * Metadata changes are applied with path-copy B-tree updates
 * (btrfs_pathcopy.c): only the root-to-leaf paths containing changed keys are
 * copied, split and journaled, and only their replaced old blocks are released.
 * No transaction walks or buffers an entire tree's item set, so the write path
 * has no global per-tree item or payload budget.
 *
 * The extent tree is updated with the same path-copy engine. The transaction
 * logs which data extents were released, which new data extents were inserted,
 * and which old/new tree blocks belong to the filesystem, checksum, root and
 * extent trees; those records are turned into incremental EXTENT_ITEM /
 * METADATA_ITEM changes plus updated BLOCK_GROUP_ITEM used counts. The extent
 * tree and root tree reference each other's new blocks and roots, so their
 * layout is planned first with the allocator's reversible planning checkpoint,
 * then replayed with the exact planned addresses in the same journal commit.
 *
 * Supported model: one reference per extent, no snapshots/clones/shared refs,
 * one tracked SYSTEM block group plus the NovaT mixed allocator block group.
 */

#include <fs/btrfs.h>
#include <fs/btrfs_tree.h>
#include <fs/btrfs_journal.h>
#include <fs/btrfs_alloc.h>
#include <fs/btrfs_mutate.h>
#include <fs/btrfs_pathcopy.h>
#include <drivers/block.h>
#include <drivers/block_cache.h>
#include <drivers/serial.h>
#include <mm/heap.h>
#include <lib/string.h>
#include <crypto.h>

#define CM_MAX_CHANGES   BTRFS_PC_MAX_CHANGES
#define CM_MAX_BLOCKS    BTRFS_PC_MAX_BLOCKS
#define CM_MAX_FREED     512
#define CM_MAX_GROUPS    8
#define CM_MAX_RANGES    512
#define CM_BASE_ARENA    (128u * 1024u)
#define CM_DYN_ARENA     (32u * 1024u)
#define CM_CSUM_ARENA    (136u * 1024u)

#define CM_EXTENT_META_SIZE (sizeof(btrfs_extent_item_t) + \
                             sizeof(btrfs_extent_inline_ref_t))
#define CM_EXTENT_DATA_SIZE (CM_EXTENT_META_SIZE + \
                             sizeof(btrfs_extent_data_ref_t))
#define CM_BLOCK_GROUP_SIZE sizeof(btrfs_block_group_item_t)

typedef struct {
    uint64_t start;
    uint64_t end;
} cm_range_t;

typedef struct {
    uint64_t bytenr;
    uint64_t length;
} cm_freed_t;

typedef struct {
    uint64_t start;
    uint64_t length;
    uint64_t used;
    uint64_t flags;
    int64_t  base_delta;
} cm_group_t;

/* Working state for one commit. Large per-transaction buffers live in a
 * heap workspace allocated by the public wrapper so the kernel BSS stays
 * below the 0x400000 ring-3 user base. */
typedef struct {
    btrfs_pc_change_t fs_changes[CM_MAX_CHANGES];
    btrfs_pc_change_t csum_changes[CM_MAX_CHANGES];
    btrfs_pc_change_t base_ext_changes[CM_MAX_CHANGES];
    btrfs_pc_change_t ext_changes[CM_MAX_CHANGES];
    uint8_t base_arena[CM_BASE_ARENA];
    uint8_t dyn_arena[CM_DYN_ARENA];
    uint8_t csum_arena[CM_CSUM_ARENA];
    cm_range_t free_ranges[CM_MAX_RANGES];
    cm_freed_t freed[CM_MAX_FREED];
    btrfs_pc_block_t fs_new[CM_MAX_BLOCKS];
    btrfs_pc_block_t fs_old[CM_MAX_BLOCKS];
    btrfs_pc_block_t csum_new[CM_MAX_BLOCKS];
    btrfs_pc_block_t csum_old[CM_MAX_BLOCKS];
    btrfs_pc_block_t root_plan_new[CM_MAX_BLOCKS];
    btrfs_pc_block_t root_plan_old[CM_MAX_BLOCKS];
    btrfs_pc_block_t ext_pred_new[CM_MAX_BLOCKS];
    btrfs_pc_block_t ext_pred_old[CM_MAX_BLOCKS];
    btrfs_pc_block_t actual_new[CM_MAX_BLOCKS];
    btrfs_pc_block_t actual_old[CM_MAX_BLOCKS];
    btrfs_pc_block_t real_new[CM_MAX_BLOCKS];
    btrfs_pc_block_t real_old[CM_MAX_BLOCKS];
    btrfs_pc_block_t real_root_new[CM_MAX_BLOCKS];
    btrfs_pc_block_t real_root_old[CM_MAX_BLOCKS];
    btrfs_node_t walk_nodes[BTRFS_MAX_LEVEL];
    uint64_t root_prealloc[CM_MAX_BLOCKS];
} cm_workspace_t;

static btrfs_pc_change_t* cm_fs_changes;
static int cm_fs_count;
static btrfs_pc_change_t* cm_csum_changes;
static int cm_csum_count;
static btrfs_pc_change_t* cm_base_ext_changes;
static int cm_base_ext_count;
static btrfs_pc_change_t* cm_ext_changes;
static int cm_ext_count;
static btrfs_pc_change_t cm_root_changes[4];
static int cm_root_count;

static uint8_t* cm_base_arena;
static uint32_t cm_base_used;
static uint8_t* cm_dyn_arena;
static uint32_t cm_dyn_used;
static uint8_t* cm_csum_arena;
static uint32_t cm_csum_used;
static uint8_t cm_root_bufs[4][512];

static cm_range_t* cm_free_ranges;
static uint32_t cm_free_range_count;
static cm_freed_t* cm_freed;
static uint32_t cm_freed_count;

static cm_group_t cm_groups[CM_MAX_GROUPS];
static uint32_t cm_group_count;

static btrfs_pc_block_t* cm_fs_new;
static uint32_t cm_fs_new_count;
static btrfs_pc_block_t* cm_fs_old;
static uint32_t cm_fs_old_count;
static btrfs_pc_block_t* cm_csum_new;
static uint32_t cm_csum_new_count;
static btrfs_pc_block_t* cm_csum_old;
static uint32_t cm_csum_old_count;
static btrfs_pc_block_t* cm_root_plan_new;
static uint32_t cm_root_plan_new_count;
static btrfs_pc_block_t* cm_root_plan_old;
static uint32_t cm_root_plan_old_count;
static btrfs_pc_block_t* cm_ext_pred_new;
static uint32_t cm_ext_pred_new_count;
static btrfs_pc_block_t* cm_ext_pred_old;
static uint32_t cm_ext_pred_old_count;
static btrfs_pc_block_t* cm_actual_new;
static btrfs_pc_block_t* cm_actual_old;
static uint32_t cm_actual_new_count;
static uint32_t cm_actual_old_count;
static btrfs_pc_block_t* cm_real_new;
static btrfs_pc_block_t* cm_real_old;
static uint32_t cm_real_new_count;
static uint32_t cm_real_old_count;
static btrfs_pc_block_t* cm_real_root_new;
static btrfs_pc_block_t* cm_real_root_old;
static uint32_t cm_real_root_new_count;
static uint32_t cm_real_root_old_count;

static btrfs_node_t cm_leaf;
static btrfs_node_t cm_scratch;
static btrfs_node_t* cm_walk_nodes;
static uint8_t cm_sb_buf[BTRFS_SUPER_INFO_SIZE];

static uint64_t cm_generation;
static int cm_initial_extent_tree;
static uint64_t* cm_root_prealloc;

/* ------------------------------------------------------------------ */
/* Small helpers                                                       */
/* ------------------------------------------------------------------ */

static uint32_t cm_crc32c(uint32_t crc, const void* data, size_t len) {
    const uint8_t* p = (const uint8_t*)data;
    while (len--) {
        crc ^= *p++;
        for (int i = 0; i < 8; i++) {
            crc = (crc >> 1) ^ (0x82F63B78u & (uint32_t)(-(int32_t)(crc & 1u)));
        }
    }
    return crc;
}

static uint64_t cm_data_ref_hash(uint64_t root, uint64_t objectid,
                                 uint64_t offset) {
    uint32_t high = 0xFFFFFFFFu;
    uint32_t low = 0xFFFFFFFFu;
    uint64_t value = root;
    high = cm_crc32c(high, &value, sizeof(value));
    value = objectid;
    low = cm_crc32c(low, &value, sizeof(value));
    value = offset;
    low = cm_crc32c(low, &value, sizeof(value));
    return ((uint64_t)high << 31) ^ (uint64_t)low;
}

static int cm_in_alloc_chunk(uint64_t bytenr, uint64_t length) {
    uint64_t start = btrfs_alloc_chunk_logical();
    uint64_t end = start + btrfs_alloc_chunk_length();
    return length > 0 && bytenr >= start && bytenr + length <= end;
}

static int cm_key_equal(const btrfs_key_t* a, const btrfs_key_t* b) {
    return btrfs_key_cmp(a, b) == 0;
}

static int cm_change_for_key(const btrfs_pc_change_t* arr, int count,
                             const btrfs_key_t* key,
                             const btrfs_pc_change_t** out) {
    for (int i = count - 1; i >= 0; i--) {
        if (cm_key_equal(&arr[i].key, key)) {
            if (out) *out = &arr[i];
            return 1;
        }
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* Group and range bookkeeping                                         */
/* ------------------------------------------------------------------ */

static int cm_find_group(uint64_t bytenr, uint64_t length) {
    for (uint32_t g = 0; g < cm_group_count; g++) {
        uint64_t start = cm_groups[g].start;
        uint64_t end = start + cm_groups[g].length;
        if (bytenr >= start && bytenr + length <= end) return (int)g;
    }
    return -1;
}

static void cm_group_delta(uint64_t bytenr, uint64_t length, int sign) {
    int g = cm_find_group(bytenr, length);
    if (g < 0) return;
    if (sign > 0) cm_groups[g].base_delta += (int64_t)length;
    else cm_groups[g].base_delta -= (int64_t)length;
}

static void cm_sort_free_ranges(void) {
    for (uint32_t i = 1; i < cm_free_range_count; i++) {
        cm_range_t r = cm_free_ranges[i];
        uint32_t j = i;
        while (j > 0 && cm_free_ranges[j - 1].start > r.start) {
            cm_free_ranges[j] = cm_free_ranges[j - 1];
            j--;
        }
        cm_free_ranges[j] = r;
    }
    uint32_t out = 0;
    for (uint32_t i = 0; i < cm_free_range_count; i++) {
        if (out > 0 &&
            cm_free_ranges[i].start <= cm_free_ranges[out - 1].end) {
            if (cm_free_ranges[i].end > cm_free_ranges[out - 1].end) {
                cm_free_ranges[out - 1].end = cm_free_ranges[i].end;
            }
        } else {
            cm_free_ranges[out++] = cm_free_ranges[i];
        }
    }
    cm_free_range_count = out;
}

static int cm_track_freed_range(uint64_t bytenr, uint64_t length) {
    if (bytenr == 0 || length == 0) return 0;
    if (length > 0xFFFFFFFFull) return -1;
    for (uint32_t i = 0; i < cm_freed_count; i++) {
        if (cm_freed[i].bytenr == bytenr && cm_freed[i].length == length) {
            return 0;
        }
    }
    if (cm_freed_count >= CM_MAX_FREED || cm_free_range_count >= CM_MAX_RANGES) {
        serial_puts("[btrfs] commit: too many released data ranges\n");
        return -1;
    }
    cm_freed[cm_freed_count].bytenr = bytenr;
    cm_freed[cm_freed_count].length = length;
    cm_freed_count++;
    cm_free_ranges[cm_free_range_count].start = bytenr;
    cm_free_ranges[cm_free_range_count].end = bytenr + length;
    cm_free_range_count++;
    return btrfs_alloc_free_range(bytenr, (uint32_t)length);
}

/* ------------------------------------------------------------------ */
/* Copy payload helpers                                                */
/* ------------------------------------------------------------------ */

static int cm_lookup_copy(uint64_t root, const btrfs_key_t* key,
                          uint8_t* out, uint32_t* size) {
    if (root == 0) return -1;
    void* payload = NULL;
    uint32_t got = 0;
    if (btrfs_lookup_item(root, key, &cm_leaf, NULL, &payload, &got) != 0) {
        return -1;
    }
    if (got > *size) return -1;
    memcpy(out, payload, got);
    *size = got;
    return 0;
}

static int cm_release_payload(const uint8_t* payload, uint32_t size) {
    if (!payload || size < sizeof(btrfs_extent_data_t)) return 0;
    btrfs_extent_data_t extent;
    memcpy(&extent, payload, sizeof(extent));
    if ((extent.type != BTRFS_FILE_EXTENT_REG &&
         extent.type != BTRFS_FILE_EXTENT_PREALLOC) ||
        extent.disk_bytenr == 0 || extent.disk_num_bytes == 0) {
        return 0;
    }
    return cm_track_freed_range(extent.disk_bytenr, extent.disk_num_bytes);
}

static int cm_release_fs_key(uint64_t old_fs_root, const btrfs_key_t* key) {
    if (old_fs_root == 0 || key->type != BTRFS_EXTENT_DATA) return 0;
    void* payload = NULL;
    uint32_t size = 0;
    if (btrfs_lookup_item(old_fs_root, key, &cm_leaf, NULL, &payload, &size) !=
        0) {
        return 0;
    }
    return cm_release_payload((const uint8_t*)payload, size);
}

/* ------------------------------------------------------------------ */
/* Filesystem change preparation                                       */
/* ------------------------------------------------------------------ */

static int cm_append_fs_change(btrfs_pc_change_t change) {
    if (cm_fs_count >= CM_MAX_CHANGES) {
        serial_puts("[btrfs] commit: too many filesystem changes\n");
        return -1;
    }
    cm_fs_changes[cm_fs_count++] = change;
    return 0;
}

static int cm_append_fs_remove(const btrfs_key_t* key) {
    btrfs_pc_change_t change = {
        .key = *key, .data = NULL, .size = 0, .remove = 1
    };
    return cm_append_fs_change(change);
}

/* Release the old extent behind a regular EXTENT_DATA change and append the
 * caller's change. A replacement releases the old extent; duplicate keys are
 * deduplicated by the path-copy engine (last change wins). */
static int cm_prepare_fs_changes(uint64_t old_fs_root, uint64_t free_inode,
                                 const btrfs_change_t* input, int nchanges) {
    cm_fs_count = 0;
    cm_freed_count = 0;
    cm_free_range_count = 0;

    if (nchanges < 0 || nchanges > CM_MAX_CHANGES) return -1;

    /* Unlink: enumerate only this inode's EXTENT_DATA keys by range instead of
     * collecting the filesystem tree, and release each old extent. */
    if (free_inode != 0) {
        btrfs_key_t first = { .objectid = free_inode,
                              .type = BTRFS_EXTENT_DATA, .offset = 0 };
        btrfs_path_t path;
        int idx = 0;
        if (btrfs_tree_search_ge(old_fs_root, &first, &path, &idx, &cm_leaf) !=
            0) {
            return -1;
        }
        for (;;) {
            int n = btrfs_leaf_nritems(&cm_leaf);
            for (int i = idx; i < n; i++) {
                btrfs_item_t ih;
                if (btrfs_leaf_get_item(&cm_leaf, i, &ih) != 0) return -1;
                if (ih.key.objectid != free_inode) goto done;
                if (ih.key.type != BTRFS_EXTENT_DATA) continue;
                void* payload = btrfs_leaf_item_ptr(&cm_leaf, &ih);
                if (!payload) return -1;
                if (cm_release_payload((const uint8_t*)payload, ih.size) != 0) {
                    return -1;
                }
                if (cm_append_fs_remove(&ih.key) != 0) return -1;
            }
            if (btrfs_path_next_leaf(&path, &cm_leaf) != 0) break;
            idx = 0;
        }
    }
done:
    for (int i = 0; i < nchanges; i++) {
        const btrfs_change_t* src = &input[i];
        btrfs_pc_change_t change = {
            .key = src->key,
            .data = src->remove ? NULL : src->data,
            .size = src->remove ? 0 : src->size,
            .remove = src->remove ? 1 : 0
        };
        if (!change.remove && change.size > 0 && !change.data) return -1;

        if (change.key.type == BTRFS_EXTENT_DATA) {
            if (change.remove) {
                if (cm_release_fs_key(old_fs_root, &change.key) != 0) return -1;
            } else {
                /* Replacing an existing EXTENT_DATA with a new allocation also
                 * releases the old one. */
                if (cm_release_fs_key(old_fs_root, &change.key) != 0) return -1;
            }
        }
        if (cm_append_fs_change(change) != 0) return -1;
    }

    cm_sort_free_ranges();
    return 0;
}

/* ------------------------------------------------------------------ */
/* Checksum pruning                                                    */
/* ------------------------------------------------------------------ */

static uint8_t* cm_csum_alloc(uint32_t size) {
    if (size > CM_CSUM_ARENA - cm_csum_used) return NULL;
    uint8_t* p = cm_csum_arena + cm_csum_used;
    cm_csum_used += size;
    return p;
}

static int cm_append_csum_change(btrfs_pc_change_t change) {
    if (cm_csum_count >= CM_MAX_CHANGES) {
        serial_puts("[btrfs] commit: too many checksum changes\n");
        return -1;
    }
    cm_csum_changes[cm_csum_count++] = change;
    return 0;
}

static int cm_csum_item_intersects(const cm_range_t* r, uint64_t base,
                                   uint64_t end) {
    return r->start < end && r->end > base;
}

static int cm_csum_append_slice(const btrfs_item_t* ih, const uint8_t* payload,
                                uint64_t base, uint64_t start, uint64_t end) {
    if (end <= start) return 0;
    if (start < base || ((start - base) % BTRFS_SECTOR_SIZE) != 0 ||
        ((end - start) % BTRFS_SECTOR_SIZE) != 0) {
        serial_puts("[btrfs] commit: unaligned checksum slice\n");
        return -1;
    }
    uint64_t offset = ((start - base) / BTRFS_SECTOR_SIZE) * BTRFS_CSUM_SIZE;
    uint64_t length = ((end - start) / BTRFS_SECTOR_SIZE) * BTRFS_CSUM_SIZE;
    if (offset + length > ih->size) return -1;
    uint8_t* copy = cm_csum_alloc((uint32_t)length);
    if (!copy) {
        serial_puts("[btrfs] commit: checksum slice arena is full\n");
        return -1;
    }
    memcpy(copy, payload + offset, (size_t)length);
    btrfs_pc_change_t change = {
        .key = { .objectid = start, .type = BTRFS_EXTENT_CSUM,
                 .offset = end - start },
        .data = copy,
        .size = (uint32_t)length,
        .remove = 0
    };
    return cm_append_csum_change(change);
}

static int cm_csum_prune_item(const btrfs_item_t* ih,
                              const btrfs_node_t* leaf) {
    if (ih->key.type != BTRFS_EXTENT_CSUM || ih->key.offset == 0) return 0;
    uint64_t base = ih->key.objectid;
    uint64_t end = base + ih->key.offset;
    int touched = 0;
    for (uint32_t r = 0; r < cm_free_range_count; r++) {
        if (cm_csum_item_intersects(&cm_free_ranges[r], base, end)) {
            touched = 1;
            break;
        }
    }
    if (!touched) return 0;

    const uint8_t* payload = (const uint8_t*)btrfs_leaf_item_ptr(leaf, ih);
    if (!payload) return -1;
    uint64_t expect = (ih->key.offset / BTRFS_SECTOR_SIZE) * BTRFS_CSUM_SIZE;
    if ((ih->key.offset % BTRFS_SECTOR_SIZE) != 0 || ih->size < expect) {
        return -1;
    }

    btrfs_pc_change_t remove = {
        .key = ih->key, .data = NULL, .size = 0, .remove = 1
    };
    if (cm_append_csum_change(remove) != 0) return -1;

    uint64_t cur = base;
    for (uint32_t r = 0; r < cm_free_range_count; r++) {
        uint64_t rs = cm_free_ranges[r].start;
        uint64_t re = cm_free_ranges[r].end;
        if (re <= cur || rs >= end) continue;
        if (rs > cur) {
            uint64_t stop = rs < end ? rs : end;
            if (cm_csum_append_slice(ih, payload, base, cur, stop) != 0) {
                return -1;
            }
        }
        if (re > cur) cur = re;
        if (cur >= end) break;
    }
    if (cur < end && cm_csum_append_slice(ih, payload, base, cur, end) != 0) {
        return -1;
    }
    return 0;
}

/* Walk only the checksum items that intersect the released ranges. The
 * checksum tree is ordered by physical-logical start, so the first item at or
 * covering the earliest range is found with one lookup and the walk stops at
 * the end of the last range instead of collecting the whole tree. */
static int cm_prune_csum_ranges(uint64_t old_csum_root) {
    if (old_csum_root == 0 || cm_free_range_count == 0) return 0;

    uint64_t first = cm_free_ranges[0].start;
    uint64_t last = cm_free_ranges[cm_free_range_count - 1].end;
    btrfs_key_t search = { .objectid = first, .type = BTRFS_EXTENT_CSUM,
                           .offset = 0 };
    btrfs_path_t path;
    int idx = 0;
    if (btrfs_tree_search_ge(old_csum_root, &search, &path, &idx, &cm_leaf) !=
        0) {
        return -1;
    }
    int n = btrfs_leaf_nritems(&cm_leaf);
    if (idx > 0) {
        btrfs_item_t prev;
        if (btrfs_leaf_get_item(&cm_leaf, idx - 1, &prev) == 0 &&
            prev.key.type == BTRFS_EXTENT_CSUM &&
            prev.key.objectid <= first &&
            prev.key.objectid + prev.key.offset > first) {
            idx--;
        }
    } else if (idx == 0) {
        btrfs_path_t prev_path = path;
        if (btrfs_path_prev_leaf(&prev_path, &cm_scratch) == 0) {
            int pn = btrfs_leaf_nritems(&cm_scratch);
            btrfs_item_t prev;
            if (pn > 0 && btrfs_leaf_get_item(&cm_scratch, pn - 1, &prev) == 0 &&
                prev.key.type == BTRFS_EXTENT_CSUM &&
                prev.key.objectid <= first &&
                prev.key.objectid + prev.key.offset > first) {
                path = prev_path;
                cm_leaf = cm_scratch;
                idx = pn - 1;
                n = pn;
            }
        }
    }

    int done = 0;
    for (;;) {
        for (int i = idx; i < n; i++) {
            btrfs_item_t ih;
            if (btrfs_leaf_get_item(&cm_leaf, i, &ih) != 0) return -1;
            if (ih.key.type == BTRFS_EXTENT_CSUM &&
                ih.key.objectid >= last) {
                done = 1;
                break;
            }
            if (cm_csum_prune_item(&ih, &cm_leaf) != 0) return -1;
        }
        if (done) break;
        if (btrfs_path_next_leaf(&path, &cm_leaf) != 0) break;
        idx = 0;
        n = btrfs_leaf_nritems(&cm_leaf);
    }
    return 0;
}

static int cm_prepare_csum_changes(uint64_t old_csum_root,
                                   const btrfs_change_t* input, int nchanges) {
    cm_csum_count = 0;
    cm_csum_used = 0;
    if (nchanges < 0 || nchanges > CM_MAX_CHANGES) return -1;
    if (cm_prune_csum_ranges(old_csum_root) != 0) return -1;
    for (int i = 0; i < nchanges; i++) {
        const btrfs_change_t* src = &input[i];
        btrfs_pc_change_t change = {
            .key = src->key,
            .data = src->remove ? NULL : src->data,
            .size = src->remove ? 0 : src->size,
            .remove = src->remove ? 1 : 0
        };
        if (!change.remove && change.size > 0 && !change.data) return -1;
        if (cm_append_csum_change(change) != 0) return -1;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* Extent-change construction                                          */
/* ------------------------------------------------------------------ */

static int cm_base_alloc(uint32_t size) {
    if (size > CM_BASE_ARENA - cm_base_used) {
        serial_puts("[btrfs] commit: extent payload arena is full\n");
        return -1;
    }
    uint32_t at = cm_base_used;
    cm_base_used += size;
    return (int)at;
}

static int cm_base_append(btrfs_pc_change_t change) {
    for (int i = 0; i < cm_base_ext_count; i++) {
        if (cm_key_equal(&cm_base_ext_changes[i].key, &change.key)) {
            cm_base_ext_changes[i] = change;
            return 0;
        }
    }
    if (cm_base_ext_count >= CM_MAX_CHANGES) {
        serial_puts("[btrfs] commit: too many base extent changes\n");
        return -1;
    }
    cm_base_ext_changes[cm_base_ext_count++] = change;
    return 0;
}

static int cm_add_base_metadata(uint64_t bytenr, uint64_t owner,
                                uint64_t generation, uint8_t level,
                                int present) {
    btrfs_pc_change_t change = {
        .key = { .objectid = bytenr, .type = BTRFS_METADATA_ITEM,
                 .offset = level },
        .data = NULL,
        .size = 0,
        .remove = present ? 0 : 1
    };
    if (present) {
        uint32_t size = (uint32_t)CM_EXTENT_META_SIZE;
        int at = cm_base_alloc(size);
        if (at < 0) return -1;
        uint8_t* payload = cm_base_arena + at;
        memset(payload, 0, size);
        btrfs_extent_item_t extent = {
            .refs = 1,
            .generation = generation,
            .flags = BTRFS_EXTENT_FLAG_TREE_BLOCK
        };
        memcpy(payload, &extent, sizeof(extent));
        btrfs_extent_inline_ref_t ref = {
            .type = BTRFS_TREE_BLOCK_REF,
            .offset = owner
        };
        memcpy(payload + sizeof(extent), &ref, sizeof(ref));
        change.data = payload;
        change.size = size;
    }
    if (cm_base_append(change) != 0) return -1;
    cm_group_delta(bytenr, BTRFS_NODE_SIZE, present ? 1 : -1);
    return 0;
}

static int cm_add_base_data(uint64_t bytenr, uint64_t length, uint64_t inode,
                            uint64_t file_offset, uint64_t generation,
                            int present) {
    btrfs_pc_change_t change = {
        .key = { .objectid = bytenr, .type = BTRFS_EXTENT_ITEM,
                 .offset = length },
        .data = NULL,
        .size = 0,
        .remove = present ? 0 : 1
    };
    if (present) {
        uint32_t size = (uint32_t)CM_EXTENT_DATA_SIZE;
        int at = cm_base_alloc(size);
        if (at < 0) return -1;
        uint8_t* payload = cm_base_arena + at;
        memset(payload, 0, size);
        btrfs_extent_item_t extent = {
            .refs = 1,
            .generation = generation,
            .flags = BTRFS_EXTENT_FLAG_DATA
        };
        memcpy(payload, &extent, sizeof(extent));
        btrfs_extent_inline_ref_t ref = {
            .type = BTRFS_EXTENT_DATA_REF,
            .offset = cm_data_ref_hash(BTRFS_FS_TREE_OBJECTID, inode,
                                       file_offset)
        };
        memcpy(payload + sizeof(extent), &ref, sizeof(ref));
        btrfs_extent_data_ref_t data_ref = {
            .root = BTRFS_FS_TREE_OBJECTID,
            .objectid = inode,
            .offset = file_offset,
            .count = 1
        };
        memcpy(payload + sizeof(extent) + sizeof(ref), &data_ref,
               sizeof(data_ref));
        change.data = payload;
        change.size = size;
    }
    if (cm_base_append(change) != 0) return -1;
    cm_group_delta(bytenr, length, present ? 1 : -1);
    return 0;
}

static int cm_block_in_list(const btrfs_pc_block_t* list, uint32_t count,
                            uint64_t bytenr) {
    for (uint32_t i = 0; i < count; i++) {
        if (list[i].bytenr == bytenr) return 1;
    }
    return 0;
}

static int cm_add_metadata_if_present(uint64_t bytenr, uint64_t owner,
                                      uint64_t generation, uint8_t level,
                                      const btrfs_pc_block_t* excluded,
                                      uint32_t excluded_count, int present) {
    if (present && cm_block_in_list(excluded, excluded_count, bytenr)) return 0;
    return cm_add_base_metadata(bytenr, owner, generation, level, present);
}

/* Recursively enumerate one old tree's blocks without collecting its items. */
static int cm_walk_old_blocks(uint64_t bytenr, uint8_t expected_level,
                              uint64_t owner, int depth,
                              const btrfs_pc_block_t* excluded,
                              uint32_t excluded_count) {
    if (depth >= BTRFS_MAX_LEVEL) return -1;
    btrfs_node_t* node = &cm_walk_nodes[depth];
    if (btrfs_load_node(bytenr, node) != 0) return -1;
    if (node->hdr->level != expected_level) return -1;
    uint64_t generation = node->hdr->generation;
    if (cm_add_metadata_if_present(bytenr, owner, generation,
                                   expected_level, excluded, excluded_count,
                                   1) != 0) {
        return -1;
    }
    if (expected_level == 0) return 0;
    uint32_t n = node->hdr->nritems;
    const btrfs_key_ptr_t* ptrs =
        (const btrfs_key_ptr_t*)(node->buf + BTRFS_HEADER_SIZE);
    for (uint32_t i = 0; i < n; i++) {
        if (cm_walk_old_blocks(ptrs[i].blockptr,
                               (uint8_t)(expected_level - 1), owner,
                               depth + 1, excluded, excluded_count) != 0) {
            return -1;
        }
    }
    return 0;
}

/* Stream the old filesystem tree leaves to seed extent records for data
 * extents that already exist when the extent tree is created. */
static int cm_seed_old_data_extents(uint64_t old_fs_root) {
    btrfs_key_t first = { .objectid = 0, .type = 0, .offset = 0 };
    btrfs_path_t path;
    int idx = 0;
    if (btrfs_tree_search_ge(old_fs_root, &first, &path, &idx, &cm_leaf) != 0) {
        return -1;
    }
    for (;;) {
        int n = btrfs_leaf_nritems(&cm_leaf);
        for (int i = idx; i < n; i++) {
            btrfs_item_t ih;
            if (btrfs_leaf_get_item(&cm_leaf, i, &ih) != 0) return -1;
            if (ih.key.type != BTRFS_EXTENT_DATA ||
                ih.size < sizeof(btrfs_extent_data_t)) {
                continue;
            }
            const btrfs_pc_change_t* final = NULL;
            if (cm_change_for_key(cm_fs_changes, cm_fs_count, &ih.key,
                                  &final)) {
                /* Replaced or removed keys are handled from the final change
                 * list (added if present, skipped if removed). */
                continue;
            }
            const btrfs_extent_data_t* ed =
                (const btrfs_extent_data_t*)btrfs_leaf_item_ptr(&cm_leaf, &ih);
            if (!ed) return -1;
            if ((ed->type != BTRFS_FILE_EXTENT_REG &&
                 ed->type != BTRFS_FILE_EXTENT_PREALLOC) ||
                ed->disk_bytenr == 0 || ed->disk_num_bytes == 0) {
                continue;
            }
            if (!cm_in_alloc_chunk(ed->disk_bytenr, ed->disk_num_bytes)) {
                continue;
            }
            if (cm_add_base_data(ed->disk_bytenr, ed->disk_num_bytes,
                                 ih.key.objectid, ih.key.offset,
                                 cm_generation, 1) != 0) {
                return -1;
            }
        }
        if (btrfs_path_next_leaf(&path, &cm_leaf) != 0) break;
        idx = 0;
    }
    return 0;
}

static int cm_add_new_data_extents(void) {
    for (int i = 0; i < cm_fs_count; i++) {
        const btrfs_pc_change_t* change = &cm_fs_changes[i];
        if (change->remove || change->key.type != BTRFS_EXTENT_DATA ||
            change->size < sizeof(btrfs_extent_data_t)) {
            continue;
        }
        int later = 0;
        for (int j = i + 1; j < cm_fs_count; j++) {
            if (cm_key_equal(&cm_fs_changes[j].key, &change->key)) {
                later = 1;
                break;
            }
        }
        if (later) continue;
        btrfs_extent_data_t ed;
        memcpy(&ed, change->data, sizeof(ed));
        if ((ed.type != BTRFS_FILE_EXTENT_REG &&
             ed.type != BTRFS_FILE_EXTENT_PREALLOC) ||
            ed.disk_bytenr == 0 || ed.disk_num_bytes == 0) {
            continue;
        }
        if (!cm_in_alloc_chunk(ed.disk_bytenr, ed.disk_num_bytes)) continue;
        if (cm_add_base_data(ed.disk_bytenr, ed.disk_num_bytes,
                             change->key.objectid, change->key.offset,
                             cm_generation, 1) != 0) {
            return -1;
        }
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* Tree update helpers                                                 */
/* ------------------------------------------------------------------ */

static int cm_capture_pc_blocks(btrfs_pc_block_t* out, uint32_t capacity,
                                uint32_t* out_count, btrfs_pc_block_t* old_out,
                                uint32_t old_capacity, uint32_t* old_count) {
    uint32_t n = btrfs_pc_new_count();
    uint32_t o = btrfs_pc_old_count();
    if (n > capacity || o > old_capacity) {
        serial_puts("[btrfs] commit: path-copy block list overflow\n");
        return -1;
    }
    for (uint32_t i = 0; i < n; i++) out[i] = *btrfs_pc_new_at(i);
    for (uint32_t i = 0; i < o; i++) old_out[i] = *btrfs_pc_old_at(i);
    *out_count = n;
    *old_count = o;
    return 0;
}

static int cm_pc_blocks_equal(const btrfs_pc_block_t* a, uint32_t acount,
                              const btrfs_pc_block_t* b, uint32_t bcount) {
    if (acount != bcount) return 0;
    for (uint32_t i = 0; i < acount; i++) {
        if (a[i].bytenr != b[i].bytenr || a[i].level != b[i].level ||
            a[i].owner != b[i].owner) {
            return 0;
        }
    }
    return 1;
}

static int cm_update_tree(uint64_t owner, uint64_t old_root, uint8_t old_level,
                          const btrfs_pc_change_t* changes, int count,
                          int allow_empty, int journal,
                          uint64_t* new_root, uint8_t* new_level) {
    return btrfs_pc_update(owner, old_root, old_level, cm_generation,
                           changes, count, allow_empty, journal,
                           new_root, new_level, NULL);
}

/* ------------------------------------------------------------------ */
/* Root tree                                                           */
/* ------------------------------------------------------------------ */

static int cm_read_root_item(uint64_t objectid, uint8_t* buf, uint32_t* size,
                             int create_missing) {
    btrfs_key_t key = { .objectid = objectid, .type = BTRFS_ROOT_ITEM,
                        .offset = 0 };
    uint32_t got = *size;
    if (cm_lookup_copy(btrfs_fs.sb.root, &key, buf, &got) == 0) {
        if (got < 247) return -1;
        *size = got;
        return 0;
    }
    if (!create_missing) return -1;
    if (*size < 439) return -1;
    memset(buf, 0, 439);
    uint32_t refs = 1;
    memcpy(buf + 216, &refs, 4);
    buf[237] = 0;
    *size = 439;
    return 0;
}

static void cm_root_item_set(uint8_t* buf, uint64_t bytenr, uint8_t level,
                             uint64_t bytes_used, uint64_t generation) {
    uint64_t value = generation;
    memcpy(buf + 160, &value, 8);
    value = bytenr;
    memcpy(buf + 176, &value, 8);
    value = bytes_used;
    memcpy(buf + 192, &value, 8);
    buf[238] = level;
    value = generation;
    memcpy(buf + 239, &value, 8);
}

static uint64_t cm_root_bytes(uint64_t old_bytes, uint32_t old_blocks,
                              uint32_t new_blocks) {
    if (old_bytes == 0) {
        return (uint64_t)new_blocks * BTRFS_NODE_SIZE;
    }
    int64_t delta =
        ((int64_t)new_blocks - (int64_t)old_blocks) * (int64_t)BTRFS_NODE_SIZE;
    if (delta < 0 && (uint64_t)(-delta) > old_bytes) return 0;
    return (uint64_t)((int64_t)old_bytes + delta);
}

/* Build root tree changes. The extent root item payload has the same size in
 * the planning pass (placeholder values) and the final pass so the tree shape
 * and planned block addresses are identical. */
static int cm_build_root_changes(int update_csum,
                                 uint64_t fs_root, uint8_t fs_level,
                                 uint64_t fs_bytes,
                                 uint64_t csum_root, uint8_t csum_level,
                                 uint64_t csum_bytes,
                                 uint64_t ext_root, uint8_t ext_level,
                                 uint64_t ext_bytes) {
    cm_root_count = 0;
    uint32_t size = sizeof(cm_root_bufs[0]);
    if (cm_read_root_item(BTRFS_FS_TREE_OBJECTID, cm_root_bufs[0], &size, 0) !=
        0) {
        return -1;
    }
    cm_root_item_set(cm_root_bufs[0], fs_root, fs_level, fs_bytes,
                     cm_generation);
    cm_root_changes[cm_root_count++] = (btrfs_pc_change_t){
        .key = { .objectid = BTRFS_FS_TREE_OBJECTID, .type = BTRFS_ROOT_ITEM,
                 .offset = 0 },
        .data = cm_root_bufs[0], .size = size, .remove = 0
    };

    if (update_csum) {
        size = sizeof(cm_root_bufs[1]);
        if (cm_read_root_item(BTRFS_CSUM_TREE_OBJECTID, cm_root_bufs[1], &size,
                              1) != 0) {
            return -1;
        }
        cm_root_item_set(cm_root_bufs[1], csum_root, csum_level, csum_bytes,
                         cm_generation);
        cm_root_changes[cm_root_count++] = (btrfs_pc_change_t){
            .key = { .objectid = BTRFS_CSUM_TREE_OBJECTID,
                     .type = BTRFS_ROOT_ITEM, .offset = 0 },
            .data = cm_root_bufs[1], .size = size, .remove = 0
        };
    }

    size = sizeof(cm_root_bufs[2]);
    if (cm_read_root_item(BTRFS_EXTENT_TREE_OBJECTID, cm_root_bufs[2], &size,
                          1) != 0) {
        return -1;
    }
    cm_root_item_set(cm_root_bufs[2], ext_root, ext_level, ext_bytes,
                     cm_generation);
    cm_root_changes[cm_root_count++] = (btrfs_pc_change_t){
        .key = { .objectid = BTRFS_EXTENT_TREE_OBJECTID, .type = BTRFS_ROOT_ITEM,
                 .offset = 0 },
        .data = cm_root_bufs[2], .size = size, .remove = 0
    };
    return 0;
}

/* ------------------------------------------------------------------ */
/* Extent tree planning and commit                                     */
/* ------------------------------------------------------------------ */

static int cm_collect_groups(void) {
    cm_group_count = 0;
    for (int i = 0; i < btrfs_fs.chunk_count; i++) {
        btrfs_chunk_map_t* map = &btrfs_fs.chunks[i];
        if (!map->used || !(map->type & BTRFS_BLOCK_GROUP_SYSTEM)) continue;
        if (cm_group_count >= CM_MAX_GROUPS) return -1;
        cm_groups[cm_group_count++] = (cm_group_t){
            .start = map->logical, .length = map->length,
            .flags = map->type, .used = 0, .base_delta = 0
        };
    }
    uint64_t chunk = btrfs_alloc_chunk_logical();
    uint64_t flags = BTRFS_BLOCK_GROUP_DATA | BTRFS_BLOCK_GROUP_METADATA;
    for (int i = 0; i < btrfs_fs.chunk_count; i++) {
        if (btrfs_fs.chunks[i].used &&
            btrfs_fs.chunks[i].logical == chunk) {
            flags = btrfs_fs.chunks[i].type;
            break;
        }
    }
    for (uint32_t g = 0; g < cm_group_count; g++) {
        if (cm_groups[g].start == chunk && cm_groups[g].length ==
            btrfs_alloc_chunk_length()) {
            flags = cm_groups[g].flags;
            goto have_mixed;
        }
    }
    if (cm_group_count >= CM_MAX_GROUPS) return -1;
    cm_groups[cm_group_count++] = (cm_group_t){
        .start = chunk, .length = btrfs_alloc_chunk_length(),
        .flags = flags, .used = 0, .base_delta = 0
    };
have_mixed:
    for (uint32_t i = 1; i < cm_group_count; i++) {
        cm_group_t group = cm_groups[i];
        uint32_t j = i;
        while (j > 0 && cm_groups[j - 1].start > group.start) {
            cm_groups[j] = cm_groups[j - 1];
            j--;
        }
        cm_groups[j] = group;
    }
    if (btrfs_fs.extent_root != 0) {
        for (uint32_t g = 0; g < cm_group_count; g++) {
            btrfs_key_t key = { .objectid = cm_groups[g].start,
                                .type = BTRFS_BLOCK_GROUP_ITEM,
                                .offset = cm_groups[g].length };
            uint8_t buf[sizeof(btrfs_block_group_item_t)];
            uint32_t size = sizeof(buf);
            if (cm_lookup_copy(btrfs_fs.extent_root, &key, buf, &size) == 0 &&
                size >= sizeof(buf)) {
                btrfs_block_group_item_t bg;
                memcpy(&bg, buf, sizeof(bg));
                cm_groups[g].used = bg.used;
            }
        }
    }
    return 0;
}

static int cm_dyn_alloc(uint32_t size) {
    if (size > CM_DYN_ARENA - cm_dyn_used) {
        serial_puts("[btrfs] commit: dynamic extent arena is full\n");
        return -1;
    }
    uint32_t at = cm_dyn_used;
    cm_dyn_used += size;
    return (int)at;
}

static int cm_ext_append(btrfs_pc_change_t change) {
    if (cm_ext_count >= CM_MAX_CHANGES) {
        serial_puts("[btrfs] commit: too many extent tree changes\n");
        return -1;
    }
    cm_ext_changes[cm_ext_count++] = change;
    return 0;
}

/* Build the full extent-tree change list for one planned/actual extent block
 * set. Base changes are copied from the payload arena built once; the extent
 * tree's own metadata items and block-group updates are rebuilt per pass. */
static int cm_build_ext_changes(const btrfs_pc_block_t* ext_new,
                                uint32_t ext_new_count,
                                const btrfs_pc_block_t* ext_old,
                                uint32_t ext_old_count) {
    cm_ext_count = 0;
    cm_dyn_used = 0;
    for (int i = 0; i < cm_base_ext_count; i++) {
        if (cm_ext_append(cm_base_ext_changes[i]) != 0) return -1;
    }

    int64_t loop_delta[CM_MAX_GROUPS];
    memset(loop_delta, 0, sizeof(loop_delta));

    for (uint32_t i = 0; i < ext_old_count; i++) {
        uint8_t level = ext_old[i].level;
        btrfs_pc_change_t change = {
            .key = { .objectid = ext_old[i].bytenr,
                     .type = BTRFS_METADATA_ITEM, .offset = level },
            .data = NULL, .size = 0, .remove = 1
        };
        if (cm_ext_append(change) != 0) return -1;
        int g = cm_find_group(ext_old[i].bytenr, BTRFS_NODE_SIZE);
        if (g >= 0) loop_delta[g] -= (int64_t)BTRFS_NODE_SIZE;
    }
    for (uint32_t i = 0; i < ext_new_count; i++) {
        uint32_t size = (uint32_t)CM_EXTENT_META_SIZE;
        int at = cm_dyn_alloc(size);
        if (at < 0) return -1;
        uint8_t* payload = cm_dyn_arena + at;
        memset(payload, 0, size);
        btrfs_extent_item_t extent = {
            .refs = 1,
            .generation = cm_generation,
            .flags = BTRFS_EXTENT_FLAG_TREE_BLOCK
        };
        memcpy(payload, &extent, sizeof(extent));
        btrfs_extent_inline_ref_t ref = {
            .type = BTRFS_TREE_BLOCK_REF,
            .offset = BTRFS_EXTENT_TREE_OBJECTID
        };
        memcpy(payload + sizeof(extent), &ref, sizeof(ref));
        btrfs_pc_change_t change = {
            .key = { .objectid = ext_new[i].bytenr,
                     .type = BTRFS_METADATA_ITEM, .offset = ext_new[i].level },
            .data = payload, .size = size, .remove = 0
        };
        if (cm_ext_append(change) != 0) return -1;
        int g = cm_find_group(ext_new[i].bytenr, BTRFS_NODE_SIZE);
        if (g >= 0) loop_delta[g] += (int64_t)BTRFS_NODE_SIZE;
    }

    for (uint32_t g = 0; g < cm_group_count; g++) {
        int64_t used = (int64_t)cm_groups[g].used +
                       cm_groups[g].base_delta + loop_delta[g];
        if (used < 0 || (uint64_t)used > cm_groups[g].length) {
            serial_printf("[btrfs] commit: block group 0x%llx used %lld is "
                          "out of range\n",
                          (unsigned long long)cm_groups[g].start,
                          (long long)used);
            return -1;
        }
        uint32_t size = (uint32_t)CM_BLOCK_GROUP_SIZE;
        int at = cm_dyn_alloc(size);
        if (at < 0) return -1;
        btrfs_block_group_item_t* bg =
            (btrfs_block_group_item_t*)(cm_dyn_arena + at);
        bg->used = (uint64_t)used;
        bg->chunk_objectid = BTRFS_FIRST_CHUNK_TREE_OBJECTID;
        bg->flags = cm_groups[g].flags;
        btrfs_pc_change_t change = {
            .key = { .objectid = cm_groups[g].start,
                     .type = BTRFS_BLOCK_GROUP_ITEM,
                     .offset = cm_groups[g].length },
            .data = (const uint8_t*)bg, .size = size, .remove = 0
        };
        if (cm_ext_append(change) != 0) return -1;
    }
    return 0;
}

static int cm_plan_extent_tree(uint64_t old_root, uint8_t old_level,
                               uint64_t* new_root_out, uint8_t* new_level_out,
                               uint32_t* new_count_out,
                               uint32_t* old_count_out) {
    cm_ext_pred_new_count = 0;
    cm_ext_pred_old_count = 0;

    for (int iter = 0; iter < 24; iter++) {
        if (cm_build_ext_changes(cm_ext_pred_new, cm_ext_pred_new_count,
                                 cm_ext_pred_old, cm_ext_pred_old_count) != 0) {
            return -1;
        }
        if (btrfs_alloc_plan_checkpoint() != 0) return -1;
        uint64_t tmp_root = 0;
        uint8_t tmp_level = 0;
        int rc = cm_update_tree(BTRFS_EXTENT_TREE_OBJECTID, old_root, old_level,
                                cm_ext_changes, cm_ext_count, 0, 0,
                                &tmp_root, &tmp_level);
        cm_actual_new_count = 0;
        cm_actual_old_count = 0;
        int capture_rc = -1;
        if (rc == 0) {
            capture_rc = cm_capture_pc_blocks(cm_actual_new, CM_MAX_BLOCKS,
                                              &cm_actual_new_count,
                                              cm_actual_old, CM_MAX_BLOCKS,
                                              &cm_actual_old_count);
        }
        btrfs_alloc_plan_restore();
        if (rc != 0 || capture_rc != 0) return -1;

        if (cm_pc_blocks_equal(cm_actual_new, cm_actual_new_count,
                               cm_ext_pred_new, cm_ext_pred_new_count) &&
            cm_pc_blocks_equal(cm_actual_old, cm_actual_old_count,
                               cm_ext_pred_old, cm_ext_pred_old_count)) {
            /* cm_ext_changes currently matches the converged layout and the
             * allocator has been restored to the state just before the trial. */
            *new_root_out = tmp_root;
            *new_level_out = tmp_level;
            *new_count_out = cm_actual_new_count;
            *old_count_out = cm_actual_old_count;
            return 0;
        }
        for (uint32_t i = 0; i < cm_actual_new_count; i++) {
            cm_ext_pred_new[i] = cm_actual_new[i];
        }
        cm_ext_pred_new_count = cm_actual_new_count;
        for (uint32_t i = 0; i < cm_actual_old_count; i++) {
            cm_ext_pred_old[i] = cm_actual_old[i];
        }
        cm_ext_pred_old_count = cm_actual_old_count;
    }
    serial_puts("[btrfs] commit: extent tree layout did not converge\n");
    return -1;
}

static int cm_extent_record_exists_in_changes(uint64_t bytenr, uint8_t type,
                                              uint64_t length) {
    for (int i = 0; i < cm_ext_count; i++) {
        btrfs_pc_change_t* change = &cm_ext_changes[i];
        if (change->remove) continue;
        if (change->key.objectid != bytenr || change->key.type != type) {
            continue;
        }
        if (type == BTRFS_EXTENT_ITEM && change->key.offset == length) {
            return 1;
        }
        if (type == BTRFS_METADATA_ITEM) return 1;
    }
    return 0;
}

/* Cross-check the transaction's allocator log against the incremental extent
 * changes. The new extent tree blocks are not on disk until the journal applies,
 * so this validates the planned records directly instead of walking them. */
static int cm_check_accounting(void) {
    for (uint32_t a = 0; a < btrfs_alloc_txn_alloc_count(); a++) {
        uint64_t start = 0;
        uint32_t blocks = 0;
        int is_data = 0;
        if (btrfs_alloc_txn_alloc_at(a, &start, &blocks, &is_data) != 0) {
            return -1;
        }
        int released = 0;
        for (uint32_t f = 0; f < btrfs_alloc_txn_free_count(); f++) {
            uint64_t fstart = 0;
            uint32_t fblocks = 0;
            if (btrfs_alloc_txn_free_at(f, &fstart, &fblocks) != 0) return -1;
            if (start >= fstart &&
                start + (uint64_t)blocks * BTRFS_NODE_SIZE <=
                    fstart + (uint64_t)fblocks * BTRFS_NODE_SIZE) {
                released = 1;
                break;
            }
        }
        if (released) continue;

        if (is_data) {
            if (!cm_extent_record_exists_in_changes(
                    start, BTRFS_EXTENT_ITEM,
                    (uint64_t)blocks * BTRFS_NODE_SIZE)) {
                serial_printf("[btrfs] commit: data allocation %llx has no "
                              "extent record\n",
                              (unsigned long long)start);
                return -1;
            }
        } else {
            for (uint32_t k = 0; k < blocks; k++) {
                uint64_t bytenr = start + (uint64_t)k * BTRFS_NODE_SIZE;
                if (!cm_extent_record_exists_in_changes(
                        bytenr, BTRFS_METADATA_ITEM, BTRFS_NODE_SIZE)) {
                    serial_printf("[btrfs] commit: metadata allocation %llx "
                                  "has no extent record\n",
                                  (unsigned long long)bytenr);
                    return -1;
                }
            }
        }
    }

    /* Freed blocks/ranges must not overlap any record added by this
     * transaction. */
    for (uint32_t f = 0; f < btrfs_alloc_txn_free_count(); f++) {
        uint64_t start = 0;
        uint32_t blocks = 0;
        if (btrfs_alloc_txn_free_at(f, &start, &blocks) != 0) return -1;
        uint64_t end = start + (uint64_t)blocks * BTRFS_NODE_SIZE;
        for (int i = 0; i < cm_ext_count; i++) {
            btrfs_pc_change_t* change = &cm_ext_changes[i];
            if (change->remove) continue;
            if (change->key.type != BTRFS_EXTENT_ITEM &&
                change->key.type != BTRFS_METADATA_ITEM) {
                continue;
            }
            uint64_t rec_start = change->key.objectid;
            uint64_t rec_len = change->key.type == BTRFS_EXTENT_ITEM
                                   ? change->key.offset
                                   : BTRFS_NODE_SIZE;
            if (rec_start < end && rec_start + rec_len > start) {
                serial_printf("[btrfs] commit: freed range %llx+%u overlaps "
                              "new extent %llx\n",
                              (unsigned long long)start,
                              (unsigned long long)(end - start),
                              (unsigned long long)rec_start);
                return -1;
            }
        }
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* Superblock / allocator commit                                       */
/* ------------------------------------------------------------------ */

static int cm_write_superblock(uint64_t root, uint8_t root_level) {
    uint32_t lba = (uint32_t)(BTRFS_SUPER_INFO_OFFSET / 512);
    for (uint32_t i = 0; i < BTRFS_SUPER_INFO_SIZE / 512; i++) {
        if (block_cache_read(btrfs_fs.device, lba + i,
                             cm_sb_buf + i * 512) != 512) {
            return -1;
        }
    }
    btrfs_superblock_t sb = btrfs_fs.sb;
    sb.generation = cm_generation;
    sb.root = root;
    sb.root_level = root_level;
    sb.bytes_used = btrfs_alloc_bytes_used();
    memcpy(cm_sb_buf, &sb, sizeof(sb));
    memset(cm_sb_buf, 0, BTRFS_CSUM_SIZE);
    blake2b(cm_sb_buf, BTRFS_CSUM_SIZE, cm_sb_buf + BTRFS_CSUM_SIZE,
            BTRFS_SUPER_INFO_SIZE - BTRFS_CSUM_SIZE);
    return btrfs_journal_add(BTRFS_SUPER_INFO_OFFSET, cm_sb_buf,
                             BTRFS_SUPER_INFO_SIZE);
}

static int cm_journal_allocator_state(void) {
    uint8_t buf[BTRFS_ALLOC_STATE_SIZE];
    if (btrfs_alloc_serialize(buf) != 0) return -1;
    uint64_t physical = 0;
    if (btrfs_map_logical(BTRFS_ALLOC_STATE_OFFSET, &physical) != 0) return -1;
    return btrfs_journal_add(physical, buf, BTRFS_ALLOC_STATE_SIZE);
}

/* ------------------------------------------------------------------ */
/* Commit                                                              */
/* ------------------------------------------------------------------ */

static int cm_commit_impl(uint64_t generation,
                          const btrfs_change_t* fs_changes, int nfs_changes,
                          const btrfs_change_t* csum_changes, int ncsum_changes,
                          uint64_t free_inode, int apply_commit) {
    cm_generation = generation;
    cm_base_used = 0;
    cm_dyn_used = 0;
    cm_csum_used = 0;
    cm_base_ext_count = 0;
    cm_fs_new_count = cm_fs_old_count = 0;
    cm_csum_new_count = cm_csum_old_count = 0;
    cm_root_plan_new_count = cm_root_plan_old_count = 0;
    cm_ext_pred_new_count = cm_ext_pred_old_count = 0;
    cm_initial_extent_tree = (btrfs_fs.extent_root == 0);

    uint64_t old_fs_root = btrfs_fs.fs_root;
    uint8_t old_fs_level = btrfs_fs.fs_root_level;
    uint64_t old_csum_root = btrfs_fs.csum_root;
    uint8_t old_csum_level = btrfs_fs.csum_root_level;
    uint64_t old_root = btrfs_fs.sb.root;
    uint8_t old_root_level = btrfs_fs.sb.root_level;
    uint64_t old_extent_root = btrfs_fs.extent_root;
    uint8_t old_extent_level = btrfs_fs.extent_root_level;

    if (cm_prepare_fs_changes(old_fs_root, free_inode, fs_changes,
                              nfs_changes) != 0) {
        return -1;
    }

    /* Filesystem tree path-copy update. */
    uint64_t new_fs_root = 0;
    uint8_t new_fs_level = 0;
    if (cm_update_tree(BTRFS_FS_TREE_OBJECTID, old_fs_root, old_fs_level,
                       cm_fs_changes, cm_fs_count, 0, 1,
                       &new_fs_root, &new_fs_level) != 0) {
        return -1;
    }
    if (cm_capture_pc_blocks(cm_fs_new, CM_MAX_BLOCKS, &cm_fs_new_count,
                             cm_fs_old, CM_MAX_BLOCKS, &cm_fs_old_count) != 0) {
        return -1;
    }
    uint64_t fs_old_bytes = 0;
    uint8_t fsb[512];
    uint32_t fss = sizeof(fsb);
    btrfs_key_t fk = { BTRFS_FS_TREE_OBJECTID, BTRFS_ROOT_ITEM, 0 };
    if (cm_lookup_copy(old_root, &fk, fsb, &fss) == 0 && fss >= 200) {
        memcpy(&fs_old_bytes, fsb + 192, 8);
    }
    uint64_t new_fs_bytes = cm_root_bytes(fs_old_bytes, cm_fs_old_count,
                                          cm_fs_new_count);

    /* Checksum tree: prune only the items intersecting released ranges, then
     * apply caller additions. */
    if (cm_prepare_csum_changes(old_csum_root, csum_changes, ncsum_changes) !=
        0) {
        return -1;
    }
    int touch_csum = cm_csum_count > 0;
    uint64_t new_csum_root = old_csum_root;
    uint8_t new_csum_level = old_csum_level;
    uint64_t new_csum_bytes = 0;
    if (touch_csum) {
        if (old_csum_root == 0) {
            if (cm_update_tree(BTRFS_CSUM_TREE_OBJECTID, 0, 0,
                               cm_csum_changes, cm_csum_count, 1, 1,
                               &new_csum_root, &new_csum_level) != 0) {
                return -1;
            }
            cm_csum_old_count = 0;
        } else {
            if (cm_update_tree(BTRFS_CSUM_TREE_OBJECTID, old_csum_root,
                               old_csum_level, cm_csum_changes,
                               cm_csum_count, 1, 1,
                               &new_csum_root, &new_csum_level) != 0) {
                return -1;
            }
        }
        if (cm_capture_pc_blocks(cm_csum_new, CM_MAX_BLOCKS,
                                 &cm_csum_new_count, cm_csum_old,
                                 CM_MAX_BLOCKS, &cm_csum_old_count) != 0) {
            return -1;
        }
        uint64_t old_bytes = 0;
        btrfs_key_t ck = { BTRFS_CSUM_TREE_OBJECTID, BTRFS_ROOT_ITEM, 0 };
        uint8_t b[512];
        uint32_t s = sizeof(b);
        if (cm_lookup_copy(old_root, &ck, b, &s) == 0 && s >= 200) {
            memcpy(&old_bytes, b + 192, 8);
        }
        new_csum_bytes = cm_root_bytes(old_bytes, cm_csum_old_count,
                                       cm_csum_new_count);
    } else {
        cm_csum_new_count = 0;
        cm_csum_old_count = 0;
    }

    /* Root-tree planning pass: determine exact new root blocks with placeholder
     * extent-root values; restore the allocator, then reserve the same blocks. */
    if (cm_build_root_changes(touch_csum, new_fs_root, new_fs_level,
                              new_fs_bytes, new_csum_root, new_csum_level,
                              new_csum_bytes, 0, 0, 0) != 0) {
        return -1;
    }
    if (btrfs_alloc_plan_checkpoint() != 0) return -1;
    uint64_t tmp_root = 0;
    uint8_t tmp_root_level = 0;
    int root_trial_rc =
        cm_update_tree(BTRFS_ROOT_TREE_OBJECTID, old_root, old_root_level,
                       cm_root_changes, cm_root_count, 0, 0,
                       &tmp_root, &tmp_root_level);
    int root_trial_capture = -1;
    if (root_trial_rc == 0) {
        root_trial_capture =
            cm_capture_pc_blocks(cm_root_plan_new, CM_MAX_BLOCKS,
                                 &cm_root_plan_new_count, cm_root_plan_old,
                                 CM_MAX_BLOCKS, &cm_root_plan_old_count);
    }
    btrfs_alloc_plan_restore();
    if (root_trial_rc != 0 || root_trial_capture != 0) return -1;

    /* Reserve the planned root blocks in the transaction allocation log. */
    for (uint32_t i = 0; i < cm_root_plan_new_count; i++) {
        uint64_t logical = 0;
        if (btrfs_alloc_block(&logical) != 0) return -1;
        if (logical != cm_root_plan_new[i].bytenr) {
            serial_puts("[btrfs] commit: root tree plan did not replay\n");
            return -1;
        }
    }

    /* Collect block groups and build the incremental extent-tree base set. */
    if (cm_collect_groups() != 0) return -1;

    /* Old tree blocks replaced by these path copies lose their metadata item;
     * new blocks gain one. */
    if (!cm_initial_extent_tree) {
        for (uint32_t i = 0; i < cm_fs_old_count; i++) {
            if (cm_add_base_metadata(cm_fs_old[i].bytenr,
                                     cm_fs_old[i].owner,
                                     cm_fs_old[i].generation,
                                     cm_fs_old[i].level, 0) != 0) {
                return -1;
            }
        }
        for (uint32_t i = 0; i < cm_csum_old_count; i++) {
            if (cm_add_base_metadata(cm_csum_old[i].bytenr,
                                     cm_csum_old[i].owner,
                                     cm_csum_old[i].generation,
                                     cm_csum_old[i].level, 0) != 0) {
                return -1;
            }
        }
        for (uint32_t i = 0; i < cm_root_plan_old_count; i++) {
            if (cm_add_base_metadata(cm_root_plan_old[i].bytenr,
                                     cm_root_plan_old[i].owner,
                                     cm_root_plan_old[i].generation,
                                     cm_root_plan_old[i].level, 0) != 0) {
                return -1;
            }
        }
        for (uint32_t i = 0; i < cm_freed_count; i++) {
            if (cm_add_base_data(cm_freed[i].bytenr, cm_freed[i].length,
                                 0, 0, generation, 0) != 0) {
                return -1;
            }
        }
    } else {
        /* Seed the new extent tree with every live block/data extent that the
         * transaction did not replace. */
        if (cm_walk_old_blocks(old_root, old_root_level,
                               BTRFS_ROOT_TREE_OBJECTID, 0,
                               cm_root_plan_old, cm_root_plan_old_count) != 0 ||
            cm_walk_old_blocks(old_fs_root, old_fs_level,
                               BTRFS_FS_TREE_OBJECTID, 0,
                               cm_fs_old, cm_fs_old_count) != 0 ||
            (old_csum_root != 0 &&
             cm_walk_old_blocks(old_csum_root, old_csum_level,
                                BTRFS_CSUM_TREE_OBJECTID, 0,
                                cm_csum_old, cm_csum_old_count) != 0) ||
            (btrfs_fs.sb.chunk_root != 0 &&
             cm_walk_old_blocks(btrfs_fs.sb.chunk_root,
                                btrfs_fs.sb.chunk_root_level,
                                BTRFS_CHUNK_TREE_OBJECTID, 0, NULL, 0) != 0)) {
            return -1;
        }
        if (cm_seed_old_data_extents(old_fs_root) != 0) return -1;
    }

    for (uint32_t i = 0; i < cm_fs_new_count; i++) {
        if (cm_add_base_metadata(cm_fs_new[i].bytenr, cm_fs_new[i].owner,
                                 generation, cm_fs_new[i].level, 1) != 0) {
            return -1;
        }
    }
    for (uint32_t i = 0; i < cm_csum_new_count; i++) {
        if (cm_add_base_metadata(cm_csum_new[i].bytenr, cm_csum_new[i].owner,
                                 generation, cm_csum_new[i].level, 1) != 0) {
            return -1;
        }
    }
    for (uint32_t i = 0; i < cm_root_plan_new_count; i++) {
        if (cm_add_base_metadata(cm_root_plan_new[i].bytenr,
                                 cm_root_plan_new[i].owner, generation,
                                 cm_root_plan_new[i].level, 1) != 0) {
            return -1;
        }
    }
    if (cm_add_new_data_extents() != 0) return -1;

    /* Plan the extent tree with self-consistent metadata records, then replay
     * with the exact same blocks and journal the writes. */
    uint64_t planned_ext_root = 0;
    uint8_t planned_ext_level = 0;
    uint32_t planned_ext_new = 0;
    uint32_t planned_ext_old = 0;
    if (cm_plan_extent_tree(old_extent_root, old_extent_level,
                            &planned_ext_root, &planned_ext_level,
                            &planned_ext_new, &planned_ext_old) != 0) {
        return -1;
    }
    uint64_t real_ext_root = 0;
    uint8_t real_ext_level = 0;
    if (cm_update_tree(BTRFS_EXTENT_TREE_OBJECTID, old_extent_root,
                       old_extent_level, cm_ext_changes, cm_ext_count, 0, 1,
                       &real_ext_root, &real_ext_level) != 0) {
        return -1;
    }
    cm_real_new_count = 0;
    cm_real_old_count = 0;
    if (cm_capture_pc_blocks(cm_real_new, CM_MAX_BLOCKS, &cm_real_new_count,
                             cm_real_old, CM_MAX_BLOCKS,
                             &cm_real_old_count) != 0) {
        return -1;
    }
    if (!cm_pc_blocks_equal(cm_real_new, cm_real_new_count, cm_ext_pred_new,
                            cm_ext_pred_new_count) ||
        !cm_pc_blocks_equal(cm_real_old, cm_real_old_count, cm_ext_pred_old,
                            cm_ext_pred_old_count) ||
        real_ext_root != planned_ext_root ||
        real_ext_level != planned_ext_level) {
        serial_puts("[btrfs] commit: extent tree did not match its plan\n");
        return -1;
    }
    if (cm_real_new_count != planned_ext_new ||
        cm_real_old_count != planned_ext_old) {
        return -1;
    }

    /* Final root tree values, laid out identically to the trial and written to
     * the reserved block addresses. */
    uint64_t old_ext_bytes = 0;
    uint8_t ext_started = 0;
    if (old_extent_root != 0) {
        btrfs_key_t ek = { BTRFS_EXTENT_TREE_OBJECTID, BTRFS_ROOT_ITEM, 0 };
        uint8_t eb[512];
        uint32_t es = sizeof(eb);
        if (cm_lookup_copy(old_root, &ek, eb, &es) == 0 && es >= 200) {
            memcpy(&old_ext_bytes, eb + 192, 8);
            ext_started = 1;
        }
    }
    uint64_t new_ext_bytes = ext_started
        ? cm_root_bytes(old_ext_bytes, cm_real_old_count, cm_real_new_count)
        : (uint64_t)cm_real_new_count * BTRFS_NODE_SIZE;
    if (cm_build_root_changes(touch_csum, new_fs_root, new_fs_level,
                              new_fs_bytes, new_csum_root, new_csum_level,
                              new_csum_bytes, real_ext_root, real_ext_level,
                              new_ext_bytes) != 0) {
        return -1;
    }

    for (uint32_t i = 0; i < cm_root_plan_new_count; i++) {
        cm_root_prealloc[i] = cm_root_plan_new[i].bytenr;
    }
    btrfs_pc_set_prealloc(cm_root_prealloc, cm_root_plan_new_count);
    uint64_t new_root = 0;
    uint8_t new_root_level = 0;
    int root_rc =
        cm_update_tree(BTRFS_ROOT_TREE_OBJECTID, old_root, old_root_level,
                       cm_root_changes, cm_root_count, 0, 1,
                       &new_root, &new_root_level);
    btrfs_pc_clear_prealloc();
    if (root_rc != 0) return -1;
    cm_real_root_new_count = 0;
    cm_real_root_old_count = 0;
    if (cm_capture_pc_blocks(cm_real_root_new, CM_MAX_BLOCKS,
                             &cm_real_root_new_count, cm_real_root_old,
                             CM_MAX_BLOCKS, &cm_real_root_old_count) != 0) {
        return -1;
    }
    if (!cm_pc_blocks_equal(cm_real_root_new, cm_real_root_new_count,
                            cm_root_plan_new, cm_root_plan_new_count) ||
        !cm_pc_blocks_equal(cm_real_root_old, cm_real_root_old_count,
                            cm_root_plan_old, cm_root_plan_old_count)) {
        serial_puts("[btrfs] commit: root tree did not match its plan\n");
        return -1;
    }

    if (cm_check_accounting() != 0) return -1;
    if (btrfs_alloc_prepare_commit() != 0) return -1;
    if (cm_write_superblock(new_root, new_root_level) != 0) return -1;
    if (cm_journal_allocator_state() != 0) return -1;

    int commit_rc;
    if (apply_commit == 1) {
        commit_rc = btrfs_journal_commit();
    } else if (apply_commit == 0) {
#if (defined(BTRFS_TRANS_TEST) && BTRFS_TRANS_TEST) || \
    (defined(BTRFS_DATA_TEST) && BTRFS_DATA_TEST) || \
    (defined(STORAGE_CRASH_TEST) && STORAGE_CRASH_TEST)
        commit_rc = btrfs_journal_commit_test(0);
#else
        serial_puts("[btrfs] commit: commit-without-apply is test-only\n");
        commit_rc = -1;
#endif
    } else {
#if defined(STORAGE_CRASH_TEST) && STORAGE_CRASH_TEST
        commit_rc = btrfs_journal_crash_commit(apply_commit);
#else
        serial_puts("[btrfs] commit: unknown commit mode is test-only\n");
        commit_rc = -1;
#endif
    }
    if (commit_rc != 0) {
        if (btrfs_journal_state() == BTRFS_JOURNAL_STATE_COMMITTED) {
            btrfs_alloc_finish();
        }
        return -1;
    }
    btrfs_alloc_finish();

    if (apply_commit == 0) {
        serial_printf("[btrfs] commit: committed generation=%llu without "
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
    btrfs_fs.extent_root = real_ext_root;
    btrfs_fs.extent_root_level = real_ext_level;
    btrfs_fs.sb.root = new_root;
    btrfs_fs.sb.root_level = new_root_level;
    btrfs_fs.generation = generation;
    btrfs_fs.sb.generation = generation;
    btrfs_fs.sb.bytes_used = btrfs_alloc_bytes_used();
    memcpy(btrfs_fs.sb.checksum, cm_sb_buf, BTRFS_CSUM_SIZE);
    btrfs_tree_cache_reset();

    serial_printf("[btrfs] commit: generation=%llu fs_root=%llx "
                  "csum_root=%llx extent_root=%llx root=%llx\n",
                  (unsigned long long)generation,
                  (unsigned long long)new_fs_root,
                  (unsigned long long)new_csum_root,
                  (unsigned long long)real_ext_root,
                  (unsigned long long)new_root);
    return 0;
}

int btrfs_mutate_commit(uint64_t generation,
                        const btrfs_change_t* fs_changes, int nfs_changes,
                        const btrfs_change_t* csum_changes, int ncsum_changes,
                        uint64_t free_inode, int apply_commit) {
    cm_workspace_t* ws =
        (cm_workspace_t*)malloc((uint32_t)sizeof(cm_workspace_t));
    if (!ws) {
        serial_puts("[btrfs] commit: out of memory\n");
        return -1;
    }
    cm_fs_changes = ws->fs_changes;
    cm_csum_changes = ws->csum_changes;
    cm_base_ext_changes = ws->base_ext_changes;
    cm_ext_changes = ws->ext_changes;
    cm_base_arena = ws->base_arena;
    cm_dyn_arena = ws->dyn_arena;
    cm_csum_arena = ws->csum_arena;
    cm_free_ranges = ws->free_ranges;
    cm_freed = ws->freed;
    cm_fs_new = ws->fs_new;
    cm_fs_old = ws->fs_old;
    cm_csum_new = ws->csum_new;
    cm_csum_old = ws->csum_old;
    cm_root_plan_new = ws->root_plan_new;
    cm_root_plan_old = ws->root_plan_old;
    cm_ext_pred_new = ws->ext_pred_new;
    cm_ext_pred_old = ws->ext_pred_old;
    cm_actual_new = ws->actual_new;
    cm_actual_old = ws->actual_old;
    cm_real_new = ws->real_new;
    cm_real_old = ws->real_old;
    cm_real_root_new = ws->real_root_new;
    cm_real_root_old = ws->real_root_old;
    cm_walk_nodes = ws->walk_nodes;
    cm_root_prealloc = ws->root_prealloc;

    int rc = cm_commit_impl(generation, fs_changes, nfs_changes,
                            csum_changes, ncsum_changes, free_inode,
                            apply_commit);

    cm_fs_changes = NULL;
    cm_csum_changes = NULL;
    cm_base_ext_changes = NULL;
    cm_ext_changes = NULL;
    cm_base_arena = NULL;
    cm_dyn_arena = NULL;
    cm_csum_arena = NULL;
    cm_free_ranges = NULL;
    cm_freed = NULL;
    cm_fs_new = NULL;
    cm_fs_old = NULL;
    cm_csum_new = NULL;
    cm_csum_old = NULL;
    cm_root_plan_new = NULL;
    cm_root_plan_old = NULL;
    cm_ext_pred_new = NULL;
    cm_ext_pred_old = NULL;
    cm_actual_new = NULL;
    cm_actual_old = NULL;
    cm_real_new = NULL;
    cm_real_old = NULL;
    cm_real_root_new = NULL;
    cm_real_root_old = NULL;
    cm_walk_nodes = NULL;
    cm_root_prealloc = NULL;
    free(ws);
    return rc;
}
