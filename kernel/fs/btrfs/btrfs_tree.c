#include <fs/btrfs_tree.h>
#include <fs/btrfs.h>
#include <drivers/block.h>
#include <drivers/block_cache.h>
#include <drivers/serial.h>
#include <lib/string.h>
#include <crypto.h>

/* Internal helpers */
static inline int min_int(int a, int b) { return a < b ? a : b; }

int btrfs_key_cmp(const btrfs_key_t* a, const btrfs_key_t* b) {
    if (a->objectid < b->objectid) return -1;
    if (a->objectid > b->objectid) return 1;
    if (a->type < b->type) return -1;
    if (a->type > b->type) return 1;
    if (a->offset < b->offset) return -1;
    if (a->offset > b->offset) return 1;
    return 0;
}

/* Simple LRU cache for nodes */
typedef struct { uint64_t bytenr; uint8_t buf[4096]; int valid; } node_cache_entry_t;
static node_cache_entry_t node_cache[8];
static int node_cache_next = 0;

static int btrfs_verify_node(btrfs_node_t* node) {
    if (!node || !node->hdr) return 0;
    
    uint8_t level = node->hdr->level;
    uint32_t nritems = node->hdr->nritems;
    if (level > 7) return 0;
    if (nritems > 1024) return 0;

    if (level == 0) {
        /* Validate leaf item offsets/sizes fit within 4K node */
        const btrfs_item_t* items = (const btrfs_item_t*)(node->buf + sizeof(btrfs_node_header_t));
        uint32_t node_size = sizeof(node->buf);
        for (uint32_t i = 0; i < nritems; i++) {
            const btrfs_item_t* ih = &items[i];
            if (ih->offset > node_size) return 0;
            if (ih->size > node_size) return 0;
            /* Payload start from end: ensure within bounds */
            uint32_t payload_start = node_size - ih->offset;
            if (payload_start + ih->size > node_size) return 0;
        }
    }
    
    /* Verify BLAKE2B checksum of the node */
    uint8_t expected_csum[32];
    memcpy(expected_csum, node->hdr->csum, 32);
    
    /* Zero out the checksum field for hashing (Btrfs does this) */
    memset((uint8_t*)node->hdr->csum, 0, 32);
    
    /* Calculate BLAKE2B hash of node */
    uint8_t calc_csum[32];
    blake2b(calc_csum, 32, node->buf, 4096);
    
    /* Restore original checksum for reference */
    memcpy((uint8_t*)node->hdr->csum, expected_csum, 32);
    
    /* Compare checksums */
    if (memcmp(calc_csum, expected_csum, 32) != 0) {
        serial_printf("[btrfs] Node checksum mismatch at 0x%llx\n", (unsigned long long)node->hdr->bytenr);
        return 0;
    }
    
    return 1;
}

int btrfs_load_node(uint64_t bytenr, btrfs_node_t* out) {
    if (!out) return -1;
    btrfs_fs_t* fs = btrfs_get_fs();
    if (!fs) return -1;
    /* Check cache */
    for (int i = 0; i < 8; i++) {
        if (node_cache[i].valid && node_cache[i].bytenr == bytenr) {
            memcpy(out->buf, node_cache[i].buf, 4096);
            out->hdr = (btrfs_node_header_t*)out->buf;
            return 0;
        }
    }
    /* Read 4096 bytes from physical bytenr using block cache layer (512-byte sectors) */
    uint32_t lba = (uint32_t)(bytenr / 512ULL);
    for (int i = 0; i < 8; i++) {
        if (block_cache_read(fs->device, lba + i, out->buf + i * 512) != 512) {
            serial_printf("[btrfs] Failed to read node sector at LBA %u\n", lba + i);
            return -1;
        }
    }
    out->hdr = (btrfs_node_header_t*)out->buf;
    if (!btrfs_verify_node(out)) {
        serial_printf("[btrfs] Node verification failed at bytenr=0x%llx\n", bytenr);
        return -1;  /* Fail on bad checksum */
    }
    /* Insert into cache */
    node_cache[node_cache_next].bytenr = bytenr;
    memcpy(node_cache[node_cache_next].buf, out->buf, 4096);
    node_cache[node_cache_next].valid = 1;
    node_cache_next = (node_cache_next + 1) & 7;
    return 0;
}

static int binary_search_key_ptr(const btrfs_key_ptr_t* arr, int n, const btrfs_key_t* key) {
    /* Return index of first pointer with key > search; if none, return n */
    int lo = 0, hi = n;
    while (lo < hi) {
        int mid = (lo + hi) >> 1;
        int cmp = btrfs_key_cmp(&arr[mid].key, key);
        if (cmp <= 0) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return lo; /* child index is lo-1 (clamped) */
}

static int binary_search_item(const btrfs_item_t* arr, int n, const btrfs_key_t* key) {
    int lo = 0, hi = n;
    while (lo < hi) {
        int mid = (lo + hi) >> 1;
        int cmp = btrfs_key_cmp(&arr[mid].key, key);
        if (cmp < 0) lo = mid + 1; else hi = mid;
    }
    if (lo < n && btrfs_key_cmp(&arr[lo].key, key) == 0) return lo;
    return -1;
}

int btrfs_tree_search(uint64_t root_bytenr, const btrfs_key_t* key, btrfs_search_result_t* out) {
    if (!key || !out) return -1;

    btrfs_node_t node;
    if (btrfs_load_node(root_bytenr, &node) != 0) return -1;

    /* Descend until leaf */
    while (node.hdr->level > 0) {
        int n = node.hdr->nritems;
        const btrfs_key_ptr_t* ptrs = (const btrfs_key_ptr_t*)(node.buf + sizeof(btrfs_node_header_t));
        int idx = binary_search_key_ptr(ptrs, n, key);
        int child = idx - 1; if (child < 0) child = 0; if (child >= n) child = n - 1;
        uint64_t child_bytenr = ptrs[child].blockptr;
        if (btrfs_load_node(child_bytenr, &node) != 0) return -1;
    }

    /* Leaf: search for exact key */
    int n = node.hdr->nritems;
    const btrfs_item_t* items = (const btrfs_item_t*)(node.buf + sizeof(btrfs_node_header_t));
    int item_index = binary_search_item(items, n, key);

    out->leaf = node;
    out->item_index = item_index;
    return 0;
}

/* Lower-bound search with path construction */
int btrfs_tree_search_ge(uint64_t root_bytenr, const btrfs_key_t* key, btrfs_path_t* path, int* index_out) {
    if (!key || !path || !index_out) return -1;
    memset(path, 0, sizeof(*path));

    if (btrfs_load_node(root_bytenr, &path->nodes[0]) != 0) return -1;
    int top = path->nodes[0].hdr->level;
    path->level = top;
    while (path->level > 0) {
        btrfs_node_t* node = &path->nodes[path->level];
        int n = node->hdr->nritems;
        const btrfs_key_ptr_t* ptrs = (const btrfs_key_ptr_t*)(node->buf + sizeof(btrfs_node_header_t));
        int lo = 0, hi = n;
        while (lo < hi) {
            int mid = (lo + hi) >> 1;
            int cmp = btrfs_key_cmp(&ptrs[mid].key, key);
            if (cmp <= 0) lo = mid + 1; else hi = mid;
        }
        int idx = lo - 1; if (idx < 0) idx = 0; if (idx >= n) idx = n - 1;
        path->index[path->level] = idx;
        if (btrfs_load_node(ptrs[idx].blockptr, &path->nodes[path->level - 1]) != 0) return -1;
        path->level--;
    }
    btrfs_node_t* leaf = &path->nodes[0];
    int n = leaf->hdr->nritems;
    const btrfs_item_t* items = (const btrfs_item_t*)(leaf->buf + sizeof(btrfs_node_header_t));
    int lo = 0, hi = n;
    while (lo < hi) {
        int mid = (lo + hi) >> 1;
        int cmp = btrfs_key_cmp(&items[mid].key, key);
        if (cmp < 0) lo = mid + 1; else hi = mid;
    }
    *index_out = lo;
    return 0;
}

static int descend_leftmost(btrfs_path_t* path) {
    while (path->level > 0) {
        btrfs_node_t* node = &path->nodes[path->level];
        int idx = path->index[path->level];
        const btrfs_key_ptr_t* ptrs = (const btrfs_key_ptr_t*)(node->buf + sizeof(btrfs_node_header_t));
        if (btrfs_load_node(ptrs[idx].blockptr, &path->nodes[path->level - 1]) != 0) return -1;
        path->index[path->level - 1] = 0;
        path->level--;
    }
    return 0;
}

int btrfs_path_next_leaf(uint64_t root_bytenr, btrfs_path_t* path) {
    (void)root_bytenr;  /* Reserved for future use */
    if (!path) return -1;
    for (int lvl = 1; lvl < 8; lvl++) {
        if (!path->nodes[lvl].hdr) break;
        if (path->nodes[lvl].hdr->level == 0) break;
        int idx = path->index[lvl];
        int n = path->nodes[lvl].hdr->nritems;
        if (idx + 1 < n) {
            path->index[lvl] = idx + 1;
            path->level = lvl;
            return descend_leftmost(path);
        }
    }
    return -1;
}

static int descend_rightmost(btrfs_path_t* path) {
    while (path->level > 0) {
        btrfs_node_t* node = &path->nodes[path->level];
        int n = node->hdr->nritems;
        int child = n - 1;
        const btrfs_key_ptr_t* ptrs = (const btrfs_key_ptr_t*)(node->buf + sizeof(btrfs_node_header_t));
        if (btrfs_load_node(ptrs[child].blockptr, &path->nodes[path->level - 1]) != 0) return -1;
        path->index[path->level - 1] = 0;
        path->level--;
    }
    return 0;
}

int btrfs_path_prev_leaf(uint64_t root_bytenr, btrfs_path_t* path) {
    (void)root_bytenr;  /* Reserved for future use */
    if (!path) return -1;
    for (int lvl = 1; lvl < 8; lvl++) {
        if (!path->nodes[lvl].hdr) break;
        if (path->nodes[lvl].hdr->level == 0) break;
        int idx = path->index[lvl];
        if (idx - 1 >= 0) {
            path->index[lvl] = idx - 1;
            path->level = lvl;
            return descend_rightmost(path);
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
    const btrfs_item_t* items = (const btrfs_item_t*)(leaf->buf + sizeof(btrfs_node_header_t));
    *out = items[index];
    return 0;
}

void* btrfs_leaf_item_ptr(const btrfs_node_t* leaf, const btrfs_item_t* hdr) {
    if (!leaf || !hdr) return 0;
    /* Leaf payloads are packed at the end of the 4K node; offset is from end */
    uint32_t off = hdr->offset;
    uint8_t* end = (uint8_t*)leaf->buf + sizeof(leaf->buf);
    return (void*)(end - off);
}

/* Simple directory lookup by linear scan within first matching leaf */
int btrfs_dir_lookup(uint64_t dir_inode, const char* name, uint64_t* child_inode_out) {
    if (!name || !child_inode_out) return -1;

    /* Start lower-bound at first DIR_ITEM of this directory */
    btrfs_key_t key = { .objectid = dir_inode, .type = BTRFS_DIR_ITEM, .offset = 0 };
    btrfs_fs_t* fs = btrfs_get_fs();
    if (!fs) return -1;
    btrfs_path_t path; int idx = 0;
    if (btrfs_tree_search_ge(fs->root_lba, &key, &path, &idx) != 0) return -1;

    size_t name_len = strlen(name);
    for (;;) {
        btrfs_node_t* leaf = &path.nodes[0];
        int n = btrfs_leaf_nritems(leaf);
        for (int i = (idx < 0 ? 0 : idx); i < n; i++) {
            btrfs_item_t ih;
            if (btrfs_leaf_get_item(leaf, i, &ih) != 0) break;
            if (ih.key.objectid != dir_inode) return -1;
            if (ih.key.type != BTRFS_DIR_ITEM) continue;
            btrfs_dir_item_t* di = (btrfs_dir_item_t*)btrfs_leaf_item_ptr(leaf, &ih);
            const char* entry_name = (const char*)((uint8_t*)di + sizeof(btrfs_dir_item_t));
            int len = (int)di->name_len;
            if ((int)name_len == len && memcmp(entry_name, name, (size_t)len) == 0) {
                *child_inode_out = di->location;
                return 0;
            }
        }
        if (btrfs_path_next_leaf(fs->root_lba, &path) != 0) break;
        idx = 0;
    }
    return -1;
}
