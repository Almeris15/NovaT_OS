#ifndef _BTRFS_PATHCOPY_H
#define _BTRFS_PATHCOPY_H

#include <stdint.h>
#include "btrfs.h"

/* Btrfs A2b path-copy B-tree updates.
 *
 * A transaction supplies a bounded list of item insertions/replacements and
 * removals. The engine descends only the root-to-leaf paths that contain those
 * keys, allocates fresh CoW blocks for the modified path, splits overfull
 * leaves/nodes, removes empty children, and journals each new block. Untouched
 * subtrees stay exactly where they are: no whole-tree item collection or
 * global per-tree item budget is involved.
 *
 * One update is active at a time. The engine records every replaced old block
 * (and queues it for allocator release) plus every new block so the extent
 * tree can update its metadata records in the same transaction. In planning
 * mode journal writes are suppressed; callers use the allocator plan
 * checkpoint to restore allocations and retry with the final layout. */

#define BTRFS_PC_MAX_CHANGES 1024
#define BTRFS_PC_MAX_BLOCKS  1024

typedef struct {
    btrfs_key_t key;
    const void* data;
    uint32_t size;
    int remove;
} btrfs_pc_change_t;

typedef struct {
    uint64_t bytenr;
    uint64_t owner;
    uint64_t generation;
    uint8_t  level;
} btrfs_pc_block_t;

/* Update one tree. `old_root` may be 0 to create a new tree from
 * insert/replace changes (no removals are valid in that case). `journal` is 1
 * for a real mutation and 0 for a planning pass. Returns 0 on success and
 * fills root/level/blocks when non-NULL. */
int btrfs_pc_update(uint64_t owner, uint64_t old_root, uint8_t old_level,
                    uint64_t generation,
                    const btrfs_pc_change_t* changes, int nchanges,
                    int allow_empty, int journal,
                    uint64_t* new_root, uint8_t* new_level,
                    uint32_t* blocks_out);

/* Consume exact preallocated tree-block addresses (used when a planned tree
 * layout has to be rebuilt with final root-item contents). */
void btrfs_pc_set_prealloc(const uint64_t* addrs, uint32_t count);
void btrfs_pc_clear_prealloc(void);

uint32_t btrfs_pc_new_count(void);
const btrfs_pc_block_t* btrfs_pc_new_at(uint32_t index);
uint32_t btrfs_pc_old_count(void);
const btrfs_pc_block_t* btrfs_pc_old_at(uint32_t index);

#endif
