#ifndef _BTRFS_TREE_H
#define _BTRFS_TREE_H

#include <stdint.h>
#include "btrfs.h"

/* On-disk node header: 101 bytes, packed. Every tree block starts with it. */
typedef struct {
    uint8_t  csum[32];      /* BLAKE2b-256 over bytes 32..nodesize-1 */
    uint8_t  fsid[16];
    uint64_t bytenr;        /* Logical address of this block */
    uint64_t flags;
    uint8_t  chunk_uuid[16];
    uint64_t generation;
    uint64_t owner;         /* Tree id this block belongs to */
    uint32_t nritems;       /* Number of items or key pointers */
    uint8_t  level;         /* 0 = leaf, >0 = internal */
} __attribute__((packed)) btrfs_node_header_t;

/* Internal node pointer (33 bytes). */
typedef struct {
    btrfs_key_t key;        /* Highest key in the child block */
    uint64_t blockptr;      /* Child logical address */
    uint64_t generation;    /* Child generation */
} __attribute__((packed)) btrfs_key_ptr_t;

/* Leaf item header (25 bytes). `offset` is measured from the end of the
 * header (BTRFS_HEADER_SIZE), not from the start of the block. */
typedef struct {
    btrfs_key_t key;
    uint32_t offset;        /* Data start - BTRFS_HEADER_SIZE */
    uint32_t size;          /* Item payload size */
} __attribute__((packed)) btrfs_item_t;

/* A node occupies exactly one 4 KiB tree block. */
typedef struct {
    uint8_t buf[BTRFS_NODE_SIZE];
    btrfs_node_header_t* hdr;
} btrfs_node_t;

/* Compact tree path: only the addresses, child indexes and child counts of the
 * nodes on the root-to-leaf chain are kept. Nodes themselves are reloaded on
 * demand, so a path costs ~140 bytes of stack instead of 32 KiB. */
typedef struct {
    uint64_t bytenr[BTRFS_MAX_LEVEL];   /* bytenr[0] = leaf, bytenr[level] = root */
    int32_t  index[BTRFS_MAX_LEVEL];    /* child index at each internal level */
    int32_t  nritems[BTRFS_MAX_LEVEL];
    int      level;                     /* root level (0 = single leaf) */
} btrfs_path_t;

/* Load a node at a logical address, verify its checksum, header fields and
 * layout, and copy it into `out` (whose hdr pointer is set to its own buf). */
int btrfs_load_node(uint64_t bytenr, btrfs_node_t* out);

/* Compare two keys: return <0 if a<b, 0 if eq, >0 if a>b */
int btrfs_key_cmp(const btrfs_key_t* a, const btrfs_key_t* b);

/* Lower-bound search: positions `path` at the first item >= key and loads that
 * leaf into `leaf_out`. index_out receives the item index (== nritems when the
 * key is past the last item of the leaf). */
int btrfs_tree_search_ge(uint64_t root_bytenr, const btrfs_key_t* key,
                         btrfs_path_t* path, int* index_out,
                         btrfs_node_t* leaf_out);

/* Move to the next/previous leaf; returns 0 on success, -1 at the end. */
int btrfs_path_next_leaf(btrfs_path_t* path, btrfs_node_t* leaf_out);
int btrfs_path_prev_leaf(btrfs_path_t* path, btrfs_node_t* leaf_out);

/* Accessors for leaf items */
int btrfs_leaf_nritems(const btrfs_node_t* leaf);
int btrfs_leaf_get_item(const btrfs_node_t* leaf, int index, btrfs_item_t* out);
void* btrfs_leaf_item_ptr(const btrfs_node_t* leaf, const btrfs_item_t* hdr);

/* Exact lookup. The leaf is loaded into the caller-provided buffer; the
 * payload pointer is into that buffer and valid until it is reloaded. */
int btrfs_lookup_item(uint64_t root_bytenr, const btrfs_key_t* key,
                      btrfs_node_t* leaf, int* index_out,
                      void** payload, uint32_t* size);

/* Directory helper: find child name in a directory inode; returns child's inode */
int btrfs_dir_lookup(uint64_t dir_inode, const char* name, uint64_t* child_inode_out,
                     btrfs_node_t* leaf);

/* Checksum helpers */
int btrfs_verify_superblock(const uint8_t* raw, btrfs_superblock_t* sb);
int btrfs_verify_node_checksum(const btrfs_node_t* node);
/* Validate checksum, header fields, and item/key-pointer layout of an
 * in-memory node without touching the block device. */
int btrfs_verify_node(const btrfs_node_t* node);

/* Drop the verified-node cache (called when a new filesystem is mounted). */
void btrfs_tree_cache_reset(void);

#endif
