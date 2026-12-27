#include <fs/btrfs_tree.h>
#include <fs/btrfs.h>
#include <drivers/block.h>
#include <drivers/block_cache.h>
#include <drivers/serial.h>
#include <lib/string.h>
#include <crypto.h>

/* Small node cache keyed by logical address. Btrfs nodes are 4 KiB. Entries are
 * copied out on every hit, so callers never hold a pointer into the cache. */
#define NODE_CACHE_ENTRIES 8
static struct {
    uint64_t bytenr;
    uint8_t  buf[BTRFS_NODE_SIZE];
    int      valid;
} node_cache[NODE_CACHE_ENTRIES];
static int node_cache_next;

/* Scratch block for the internal nodes visited while descending a tree. Only
 * internal nodes are staged here; the leaf is written straight into the
 * caller's buffer, so no caller ever sees this state. */
static btrfs_node_t descend_scratch;

void btrfs_tree_cache_reset(void) {
    memset(node_cache, 0, sizeof(node_cache));
    node_cache_next = 0;
}

int btrfs_key_cmp(const btrfs_key_t* a, const btrfs_key_t* b) {
    if (a->objectid < b->objectid) return -1;
    if (a->objectid > b->objectid) return 1;
    if (a->type < b->type) return -1;
    if (a->type > b->type) return 1;
    if (a->offset < b->offset) return -1;
    if (a->offset > b->offset) return 1;
    return 0;
}

int btrfs_verify_superblock(const uint8_t* raw, btrfs_superblock_t* sb) {
    if (!raw || !sb) return -1;

    uint8_t calculated[BTRFS_CSUM_SIZE];
    blake2b(calculated, BTRFS_CSUM_SIZE, raw + BTRFS_CSUM_SIZE,
            BTRFS_SUPER_INFO_SIZE - BTRFS_CSUM_SIZE);

    if (memcmp(calculated, raw, BTRFS_CSUM_SIZE) != 0) {
        serial_puts("[btrfs] Superblock checksum mismatch\n");
        return -1;
    }

    memcpy(sb, raw, sizeof(*sb));

    if (memcmp(sb->magic, BTRFS_MAGIC, BTRFS_MAGIC_LEN) != 0) {
        serial_puts("[btrfs] Invalid superblock magic\n");
        return -1;
    }
    if (sb->bytenr != BTRFS_SUPER_INFO_OFFSET) {
        serial_printf("[btrfs] Superblock has unexpected bytenr %llx\n",
                      (unsigned long long)sb->bytenr);
        return -1;
    }
    if (sb->sectorsize != BTRFS_SECTOR_SIZE ||
        sb->nodesize != BTRFS_NODE_SIZE ||
        sb->leafsize != BTRFS_NODE_SIZE) {
        serial_printf("[btrfs] Unsupported sector/node size (%u/%u/%u)\n",
                      sb->sectorsize, sb->nodesize, sb->leafsize);
        return -1;
    }
    if (sb->num_devices != 1) {
        serial_printf("[btrfs] Unsupported device count %llu\n",
                      (unsigned long long)sb->num_devices);
        return -1;
    }
    if (sb->csum_type != BTRFS_CSUM_TYPE_BLAKE2) {
        serial_printf("[btrfs] Unsupported checksum type %u\n", sb->csum_type);
        return -1;
    }
    if (sb->compat_flags & ~BTRFS_SUPPORTED_COMPAT) {
        serial_printf("[btrfs] Unsupported compatible features %llx\n",
                      (unsigned long long)sb->compat_flags);
        return -1;
    }
    if (sb->compat_ro_flags & ~BTRFS_SUPPORTED_COMPAT_RO) {
        serial_printf("[btrfs] Unsupported read-only compatible features %llx\n",
                      (unsigned long long)sb->compat_ro_flags);
        return -1;
    }
    if (sb->incompat_flags & ~BTRFS_SUPPORTED_INCOMPAT) {
        serial_printf("[btrfs] Unsupported incompatible features %llx\n",
                      (unsigned long long)sb->incompat_flags);
        return -1;
    }
    if (sb->sys_chunk_array_size == 0 ||
        sb->sys_chunk_array_size > BTRFS_SYSTEM_CHUNK_ARRAY_SIZE) {
        serial_printf("[btrfs] Invalid system chunk array size %u\n",
                      sb->sys_chunk_array_size);
        return -1;
    }
    if (sb->total_bytes == 0 || sb->nodesize != sb->leafsize ||
        sb->total_bytes < (uint64_t)sb->nodesize * 8ULL) {
        serial_printf("[btrfs] Invalid filesystem size %llu\n",
                      (unsigned long long)sb->total_bytes);
        return -1;
    }
    return 0;
}

int btrfs_verify_node_checksum(const btrfs_node_t* node) {
    if (!node || !node->hdr) return -1;
    uint8_t calculated[BTRFS_CSUM_SIZE];
    blake2b(calculated, BTRFS_CSUM_SIZE, node->buf + BTRFS_CSUM_SIZE,
            BTRFS_NODE_SIZE - BTRFS_CSUM_SIZE);
    if (memcmp(calculated, node->hdr->csum, BTRFS_CSUM_SIZE) != 0) {
        serial_printf("[btrfs] Node checksum mismatch at %llx\n",
                      (unsigned long long)node->hdr->bytenr);
        return -1;
    }
    return 0;
}

static int verify_leaf_layout(const btrfs_node_t* node) {
    uint32_t nritems = node->hdr->nritems;
    uint32_t array_end = BTRFS_HEADER_SIZE + nritems * (uint32_t)sizeof(btrfs_item_t);
    if (array_end > BTRFS_NODE_SIZE) {
        serial_printf("[btrfs] Leaf item array overflows: nritems=%u\n", nritems);
        return -1;
    }

    const btrfs_item_t* items =
        (const btrfs_item_t*)(node->buf + BTRFS_HEADER_SIZE);
    uint32_t expected_end = BTRFS_NODE_SIZE;
    for (uint32_t i = 0; i < nritems; i++) {
        uint32_t start = BTRFS_HEADER_SIZE + items[i].offset;
        uint32_t end = start + items[i].size;
        if (end < start || start < array_end || end > BTRFS_NODE_SIZE) {
            serial_printf("[btrfs] Leaf item %u out of range (start=%u end=%u)\n",
                          i, start, end);
            return -1;
        }
        if (end != expected_end) {
            serial_printf("[btrfs] Leaf item %u is not contiguous (end=%u expected=%u)\n",
                          i, end, expected_end);
            return -1;
        }
        if (i > 0 && btrfs_key_cmp(&items[i - 1].key, &items[i].key) >= 0) {
            serial_printf("[btrfs] Leaf keys are not strictly ascending at %u\n", i);
            return -1;
        }
        expected_end = start;
    }
    return 0;
}

static int verify_node_layout(const btrfs_node_t* node) {
    uint32_t nritems = node->hdr->nritems;
    uint8_t level = node->hdr->level;

    if (level >= BTRFS_MAX_LEVEL) {
        serial_printf("[btrfs] Node level %u out of range\n", level);
        return -1;
    }
    uint32_t max_items = level == 0
        ? (BTRFS_NODE_SIZE - BTRFS_HEADER_SIZE) / (uint32_t)sizeof(btrfs_item_t)
        : (BTRFS_NODE_SIZE - BTRFS_HEADER_SIZE) / (uint32_t)sizeof(btrfs_key_ptr_t);
    /* An empty checksum tree is represented by a level-0 leaf with no items.
     * Internal nodes still require at least one child pointer. */
    if ((level == 0 && nritems > max_items) ||
        (level > 0 && (nritems == 0 || nritems > max_items))) {
        serial_printf("[btrfs] Node nritems %u out of range\n", nritems);
        return -1;
    }
    if (level == 0) return verify_leaf_layout(node);

    const btrfs_key_ptr_t* ptrs =
        (const btrfs_key_ptr_t*)(node->buf + BTRFS_HEADER_SIZE);
    for (uint32_t i = 0; i < nritems; i++) {
        if (ptrs[i].blockptr == 0) {
            serial_printf("[btrfs] Node key pointer %u is null\n", i);
            return -1;
        }
        if (i > 0 && btrfs_key_cmp(&ptrs[i - 1].key, &ptrs[i].key) >= 0) {
            serial_printf("[btrfs] Node keys are not strictly ascending at %u\n", i);
            return -1;
        }
    }
    return 0;
}

int btrfs_verify_node(const btrfs_node_t* node) {
    if (!node || !node->hdr) return -1;
    if (btrfs_verify_node_checksum(node) != 0) return -1;
    return verify_node_layout(node);
}

int btrfs_load_node(uint64_t bytenr, btrfs_node_t* out) {
    if (!out) return -1;
    btrfs_fs_t* fs = btrfs_get_fs();
    if (!fs || !fs->mounted) return -1;

    out->hdr = (btrfs_node_header_t*)out->buf;

    for (int i = 0; i < NODE_CACHE_ENTRIES; i++) {
        if (node_cache[i].valid && node_cache[i].bytenr == bytenr) {
            memcpy(out->buf, node_cache[i].buf, BTRFS_NODE_SIZE);
            return 0;
        }
    }

    uint64_t physical = 0;
    if (btrfs_map_logical(bytenr, &physical) != 0) {
        serial_printf("[btrfs] Cannot map node at %llx\n",
                      (unsigned long long)bytenr);
        return -1;
    }

    uint32_t lba = (uint32_t)(physical / 512ULL);
    for (int i = 0; i < BTRFS_NODE_SIZE / 512; i++) {
        if (block_cache_read(fs->device, lba + (uint32_t)i,
                             out->buf + (uint32_t)i * 512) != 512) {
            serial_printf("[btrfs] Failed to read node sector at LBA %u\n",
                          lba + (uint32_t)i);
            return -1;
        }
    }

    if (out->hdr->bytenr != bytenr) {
        serial_printf("[btrfs] Node bytenr mismatch: header=%llx expected=%llx\n",
                      (unsigned long long)out->hdr->bytenr,
                      (unsigned long long)bytenr);
        return -1;
    }
    if (memcmp(out->hdr->fsid, fs->sb.fsid, BTRFS_FSID_SIZE) != 0) {
        serial_printf("[btrfs] Node at %llx belongs to another filesystem\n",
                      (unsigned long long)bytenr);
        return -1;
    }
    if (btrfs_verify_node(out) != 0) return -1;

    node_cache[node_cache_next].bytenr = bytenr;
    memcpy(node_cache[node_cache_next].buf, out->buf, BTRFS_NODE_SIZE);
    node_cache[node_cache_next].valid = 1;
    node_cache_next = (node_cache_next + 1) % NODE_CACHE_ENTRIES;
    return 0;
}

/* First key pointer whose key is >= the search key. Btrfs stores the highest
 * key of each child, so the matching child is the lower bound. */
static int lower_bound_key_ptr(const btrfs_key_ptr_t* arr, int n, const btrfs_key_t* key) {
    int lo = 0, hi = n;
    while (lo < hi) {
        int mid = (lo + hi) >> 1;
        if (btrfs_key_cmp(&arr[mid].key, key) < 0) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

static int lower_bound_item(const btrfs_item_t* arr, int n, const btrfs_key_t* key) {
    int lo = 0, hi = n;
    while (lo < hi) {
        int mid = (lo + hi) >> 1;
        if (btrfs_key_cmp(&arr[mid].key, key) < 0) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

static int path_load_leaf(const btrfs_path_t* path, btrfs_node_t* leaf_out) {
    return btrfs_load_node(path->bytenr[0], leaf_out);
}

/* From the node at `from`, follow the child selected by the caller (and the
 * leftmost child at every lower level) down to the leaf. `path->index[from]`
 * was already advanced by btrfs_path_next_leaf(); it must be preserved. */
static int descend_leftmost(btrfs_path_t* path, int from, btrfs_node_t* leaf_out) {
    for (int l = from; l > 0; l--) {
        if (btrfs_load_node(path->bytenr[l], &descend_scratch) != 0) return -1;
        int n = (int)descend_scratch.hdr->nritems;
        if (n <= 0) return -1;
        path->nritems[l] = n;
        int idx = (l == from) ? path->index[l] : 0;
        if (idx < 0 || idx >= n) return -1;
        path->index[l] = idx;
        const btrfs_key_ptr_t* ptrs =
            (const btrfs_key_ptr_t*)(descend_scratch.buf + BTRFS_HEADER_SIZE);
        uint64_t child = ptrs[idx].blockptr;
        path->bytenr[l - 1] = child;
        if (l == 1) return btrfs_load_node(child, leaf_out);
    }
    return path_load_leaf(path, leaf_out);
}

/* From the node at `from`, follow the child selected by the caller (and the
 * rightmost child at every lower level) down to the leaf. */
static int descend_rightmost(btrfs_path_t* path, int from, btrfs_node_t* leaf_out) {
    for (int l = from; l > 0; l--) {
        if (btrfs_load_node(path->bytenr[l], &descend_scratch) != 0) return -1;
        int n = (int)descend_scratch.hdr->nritems;
        if (n <= 0) return -1;
        path->nritems[l] = n;
        int idx = (l == from) ? path->index[l] : n - 1;
        if (idx < 0 || idx >= n) return -1;
        path->index[l] = idx;
        const btrfs_key_ptr_t* ptrs =
            (const btrfs_key_ptr_t*)(descend_scratch.buf + BTRFS_HEADER_SIZE);
        uint64_t child = ptrs[idx].blockptr;
        path->bytenr[l - 1] = child;
        if (l == 1) return btrfs_load_node(child, leaf_out);
    }
    return path_load_leaf(path, leaf_out);
}

int btrfs_tree_search_ge(uint64_t root_bytenr, const btrfs_key_t* key,
                         btrfs_path_t* path, int* index_out,
                         btrfs_node_t* leaf_out) {
    if (!key || !path || !index_out || !leaf_out) return -1;
    memset(path, 0, sizeof(*path));

    if (btrfs_load_node(root_bytenr, &descend_scratch) != 0) return -1;
    int top = descend_scratch.hdr->level;
    if (top >= BTRFS_MAX_LEVEL) return -1;

    path->level = top;
    path->bytenr[top] = root_bytenr;
    path->nritems[top] = (int)descend_scratch.hdr->nritems;

    for (int l = top; l > 0; l--) {
        uint64_t child = 0;
        int idx = 0;
        int n = (int)descend_scratch.hdr->nritems;
        const btrfs_key_ptr_t* ptrs =
            (const btrfs_key_ptr_t*)(descend_scratch.buf + BTRFS_HEADER_SIZE);
        idx = lower_bound_key_ptr(ptrs, n, key);
        if (idx >= n) idx = n - 1;
        if (idx < 0) return -1;
        child = ptrs[idx].blockptr;
        path->index[l] = idx;
        path->bytenr[l - 1] = child;

        if (l == 1) {
            if (btrfs_load_node(child, leaf_out) != 0) return -1;
            path->nritems[0] = (int)leaf_out->hdr->nritems;
        } else {
            if (btrfs_load_node(child, &descend_scratch) != 0) return -1;
            path->nritems[l - 1] = (int)descend_scratch.hdr->nritems;
        }
    }

    if (top == 0) {
        if (btrfs_load_node(root_bytenr, leaf_out) != 0) return -1;
        path->nritems[0] = (int)leaf_out->hdr->nritems;
    }

    int n = (int)leaf_out->hdr->nritems;
    const btrfs_item_t* items =
        (const btrfs_item_t*)(leaf_out->buf + BTRFS_HEADER_SIZE);
    *index_out = lower_bound_item(items, n, key);
    return 0;
}

int btrfs_path_next_leaf(btrfs_path_t* path, btrfs_node_t* leaf_out) {
    if (!path || !leaf_out) return -1;
    for (int l = 1; l <= path->level; l++) {
        if (path->index[l] + 1 < path->nritems[l]) {
            path->index[l]++;
            return descend_leftmost(path, l, leaf_out);
        }
    }
    return -1;
}

int btrfs_path_prev_leaf(btrfs_path_t* path, btrfs_node_t* leaf_out) {
    if (!path || !leaf_out) return -1;
    for (int l = 1; l <= path->level; l++) {
        if (path->index[l] - 1 >= 0) {
            path->index[l]--;
            return descend_rightmost(path, l, leaf_out);
        }
    }
    return -1;
}

int btrfs_leaf_nritems(const btrfs_node_t* leaf) {
    return leaf ? (int)leaf->hdr->nritems : 0;
}

int btrfs_leaf_get_item(const btrfs_node_t* leaf, int index, btrfs_item_t* out) {
    if (!leaf || !out) return -1;
    if (index < 0 || index >= (int)leaf->hdr->nritems) return -1;
    const btrfs_item_t* items =
        (const btrfs_item_t*)(leaf->buf + BTRFS_HEADER_SIZE);
    *out = items[index];
    return 0;
}

void* btrfs_leaf_item_ptr(const btrfs_node_t* leaf, const btrfs_item_t* hdr) {
    if (!leaf || !hdr) return 0;
    uint32_t start = BTRFS_HEADER_SIZE + hdr->offset;
    if (start > BTRFS_NODE_SIZE || hdr->size > BTRFS_NODE_SIZE - start) return 0;
    return (void*)(leaf->buf + start);
}

int btrfs_lookup_item(uint64_t root_bytenr, const btrfs_key_t* key,
                      btrfs_node_t* leaf, int* index_out,
                      void** payload, uint32_t* size) {
    if (!key || !leaf) return -1;

    btrfs_path_t path;
    int idx = 0;
    if (btrfs_tree_search_ge(root_bytenr, key, &path, &idx, leaf) != 0) return -1;
    btrfs_item_t ih;
    if (btrfs_leaf_get_item(leaf, idx, &ih) != 0) return -1;
    if (btrfs_key_cmp(&ih.key, key) != 0) return -1;

    void* ptr = btrfs_leaf_item_ptr(leaf, &ih);
    if (!ptr) return -1;
    if (index_out) *index_out = idx;
    if (payload) *payload = ptr;
    if (size) *size = ih.size;
    return 0;
}

int btrfs_dir_lookup(uint64_t dir_inode, const char* name, uint64_t* child_inode_out,
                     btrfs_node_t* leaf) {
    if (!name || !child_inode_out || !leaf) return -1;
    btrfs_fs_t* fs = btrfs_get_fs();
    if (!fs || !fs->mounted) return -1;

    btrfs_key_t key = { .objectid = dir_inode, .type = BTRFS_DIR_ITEM, .offset = 0 };
    btrfs_path_t path;
    int idx = 0;
    if (btrfs_tree_search_ge(fs->fs_root, &key, &path, &idx, leaf) != 0) return -1;

    size_t name_len = strlen(name);
    for (;;) {
        int n = btrfs_leaf_nritems(leaf);
        for (int i = (idx < 0 ? 0 : idx); i < n; i++) {
            btrfs_item_t ih;
            if (btrfs_leaf_get_item(leaf, i, &ih) != 0) break;
            if (ih.key.objectid != dir_inode) return -1;
            if (ih.key.type != BTRFS_DIR_ITEM) continue;
            btrfs_dir_item_t* di = (btrfs_dir_item_t*)btrfs_leaf_item_ptr(leaf, &ih);
            if (!di || ih.size < sizeof(btrfs_dir_item_t)) continue;
            if ((uint32_t)ih.size < sizeof(btrfs_dir_item_t) + di->name_len) continue;
            const char* entry_name = (const char*)((uint8_t*)di + sizeof(btrfs_dir_item_t));
            if (name_len == di->name_len &&
                memcmp(entry_name, name, name_len) == 0) {
                *child_inode_out = di->location.objectid;
                return 0;
            }
        }
        if (btrfs_path_next_leaf(&path, leaf) != 0) break;
        idx = 0;
    }
    return -1;
}
