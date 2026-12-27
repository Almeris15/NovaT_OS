#ifndef _BTRFS_MUTATE_H
#define _BTRFS_MUTATE_H

#include <stdint.h>
#include "btrfs.h"

/* NovaT Btrfs mutation transactions (S2 metadata, S3 data, A3 extent tree).
 *
 * A transaction is a bounded set of item changes for the filesystem tree plus
 * an optional set of item changes for the checksum tree. The mutation engine
 * applies them with path-copy B-tree updates (btrfs_pathcopy.c), CoW-allocates
 * every new block, plans and updates the extent tree (data extents, metadata
 * items for every live tree block, and the block-group accounting), journals
 * the new tree blocks, the superblock and the allocator state, and commits
 * through the S1 redo journal. Callers must open the transaction with
 * btrfs_journal_begin() and btrfs_alloc_snapshot() and abort/rollback on
 * failure.
 *
 * `free_inode` releases every data extent owned by that inode: the extent
 * items are dropped from the collected tree, their data blocks are freed and
 * the matching checksum ranges are pruned. unlink uses it to release a file.
 * Removing an EXTENT_DATA item through a regular change releases that extent's
 * data blocks and checksums as well, which is what range writes and truncation
 * use. */

typedef struct {
    btrfs_key_t key;
    const void* data;   /* payload; ignored when remove != 0 */
    uint32_t size;
    int remove;
} btrfs_change_t;

/* Commit the transaction. `apply_commit` is 1 for a normal commit. The data
 * self-test passes 0 to stop after the journal commit point without applying
 * the entries, which models a crash before the write-back phase. */
int btrfs_mutate_commit(uint64_t generation,
                        const btrfs_change_t* fs_changes, int nfs_changes,
                        const btrfs_change_t* csum_changes, int ncsum_changes,
                        uint64_t free_inode, int apply_commit);

#endif
