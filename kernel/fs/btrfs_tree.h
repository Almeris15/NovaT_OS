#ifndef _BTRFS_TREE_H
#define _BTRFS_TREE_H

#include <stdint.h>
#include "btrfs.h"

/* On-disk node header (simplified to essentials we need) */
typedef struct {
    uint8_t  csum[32];
    uint8_t  fsid[16];
    uint64_t bytenr;        /* physical address of this node (bytes) */
    uint64_t flags;         /* not used */
    uint8_t  chunk_uuid[16];
    uint64_t generation;
    uint64_t owner;         /* which tree this block belongs to */
    uint32_t nritems;       /* number of items or pointers */
    uint8_t  level;         /* 0 = leaf, >0 = internal */
    uint8_t  reserved[0x100 - 0x65]; /* pad to typical header size (approx) */
} __attribute__((packed)) btrfs_node_header_t;

/* Internal node pointer item */
typedef struct {
    btrfs_key_t key;        /* highest key in the child block */
    uint64_t blockptr;      /* child's bytenr (physical address in bytes) */
    uint64_t generation;    /* child's generation */
} __attribute__((packed)) btrfs_key_ptr_t;

/* Leaf item header */
typedef struct {
    btrfs_key_t key;        /* key for this item */
    uint32_t offset;        /* from end of leaf */
    uint32_t size;          /* item payload size */
} __attribute__((packed)) btrfs_item_t;

/* In-memory node wrapper */
typedef struct {
    uint8_t buf[4096];
    btrfs_node_header_t* hdr;
} btrfs_node_t;

/* Tree search results */
typedef struct {
    btrfs_node_t leaf;
    int item_index;         /* index in leaf's items array; -1 if not exact */
} btrfs_search_result_t;

/* Tree path for iteration across leaves */
typedef struct {
    btrfs_node_t nodes[8];   /* up to 8 levels deep */
    int index[8];            /* child index at each level */
    int level;               /* current level (0 = leaf) */
} btrfs_path_t;

/* Load a node at physical bytenr into memory (4096 bytes) */
int btrfs_load_node(uint64_t bytenr, btrfs_node_t* out);

/* Compare two keys: return <0 if a<b, 0 if eq, >0 if a>b */
int btrfs_key_cmp(const btrfs_key_t* a, const btrfs_key_t* b);

/* Search for a key starting at root; if found in leaf, returns index */
int btrfs_tree_search(uint64_t root_bytenr, const btrfs_key_t* key, btrfs_search_result_t* out);

/* Lower-bound search: returns leaf path and first index >= key */
int btrfs_tree_search_ge(uint64_t root_bytenr, const btrfs_key_t* key, btrfs_path_t* path, int* index_out);

/* Move to next/previous leaf; returns 0 on success, -1 if end */
int btrfs_path_next_leaf(uint64_t root_bytenr, btrfs_path_t* path);
int btrfs_path_prev_leaf(uint64_t root_bytenr, btrfs_path_t* path);

/* Accessors for leaf items */
int btrfs_leaf_nritems(const btrfs_node_t* leaf);
int btrfs_leaf_get_item(const btrfs_node_t* leaf, int index, btrfs_item_t* out);
void* btrfs_leaf_item_ptr(const btrfs_node_t* leaf, const btrfs_item_t* hdr);

/* Directory helper: find child name in a directory inode; returns child's inode */
int btrfs_dir_lookup(uint64_t dir_inode, const char* name, uint64_t* child_inode_out);

#endif
