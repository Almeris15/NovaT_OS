#ifndef _BTRFS_ALLOC_H
#define _BTRFS_ALLOC_H

#include <stdint.h>

/* NovaT S2 extent allocator.
 *
 * The Btrfs extent tree is not maintained by the S2 mutation path yet. Instead
 * a writable image carries one allocator state block inside its mixed chunk at
 * a fixed logical address. The block is a simple append allocator with a
 * persisted free list: new tree blocks come from the free list first and then
 * from an ever-advancing cursor. A block freed by a transaction is not reusable
 * until that transaction has committed, so a crash before the commit point
 * always leaves the previous tree intact.
 *
 * The state block is journaled together with the tree blocks, which makes the
 * cursor, free list, inode counter and generation durable at the same commit
 * point as the tree itself. Images without this block (including mkfs.btrfs
 * output) mount read-only.
 */

#define BTRFS_ALLOC_MAGIC "NVTALLOC"
#define BTRFS_ALLOC_VERSION 1u
#define BTRFS_ALLOC_STATE_OFFSET 0x230000ULL
#define BTRFS_ALLOC_STATE_SIZE 4096
#define BTRFS_ALLOC_MAX_FREE 500

typedef struct {
    uint8_t  magic[8];
    uint32_t version;
    uint32_t free_count;
    uint64_t cursor;
    uint64_t chunk_logical;
    uint64_t chunk_length;
    uint64_t next_inode;
    uint64_t next_dir_index;
    uint64_t bytes_used;
    uint8_t  checksum[32];
    uint64_t free[BTRFS_ALLOC_MAX_FREE];
} __attribute__((packed)) btrfs_alloc_state_t;

_Static_assert(sizeof(btrfs_alloc_state_t) == BTRFS_ALLOC_STATE_SIZE,
               "allocator state block must be exactly 4096 bytes");

/* Read and validate the allocator state block. Called by btrfs_mount_rw(). */
int btrfs_alloc_load(void);
int btrfs_alloc_is_ready(void);

/* Transaction bookkeeping. snapshot() copies the committed state; rollback()
 * restores it and discards every allocation/free made by the transaction. */
int btrfs_alloc_snapshot(void);
void btrfs_alloc_rollback(void);

/* Allocate/free one 4 KiB block in the allocator's chunk. Freeing a block that
 * is outside the chunk is a no-op so unlinking a file whose data lives in
 * another chunk does not fail the whole operation. */
int btrfs_alloc_block(uint64_t* logical_out);
int btrfs_alloc_free(uint64_t logical);

/* Merge deferred frees into the persisted free list and update bytes_used.
 * Called once, after the tree blocks are journaled and before serializing. The
 * transaction stays open so a failure before the journal commit point can still
 * roll the allocator back. */
int btrfs_alloc_prepare_commit(void);

/* Close a transaction that reached the journal commit point. */
void btrfs_alloc_finish(void);

/* Serialize the committed state into a 4096-byte journal payload. */
int btrfs_alloc_serialize(uint8_t out[BTRFS_ALLOC_STATE_SIZE]);

uint64_t btrfs_alloc_next_inode(void);
uint64_t btrfs_alloc_next_dir_index(void);
uint64_t btrfs_alloc_bytes_used(void);

#endif
