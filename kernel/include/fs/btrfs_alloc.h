#ifndef _BTRFS_ALLOC_H
#define _BTRFS_ALLOC_H

#include <stdint.h>

/* NovaT S2/S3/A3 extent allocator.
 *
 * Writable images carry one allocator state block inside their mixed chunk at a
 * fixed logical address. The block is a simple block allocator with a persisted
 * free list: new tree blocks come from the free list first and then from an
 * ever-advancing cursor. A block freed by a transaction is not reused until
 * that transaction has committed, so a crash before the commit point always
 * leaves the previous tree intact.
 *
 * Version 2 stores the free list as coalesced (start, block count) ranges
 * rather than single blocks. A range write frees whole extents, so a file
 * rewrite or unlink can release megabytes in one transaction without
 * overflowing the fixed 4096-byte state block. Adjacent ranges are merged on
 * insert, and a range that ends at the append cursor is folded back into the
 * cursor at commit time.
 *
 * The allocator remains the authority for what is free; the Btrfs extent tree
 * is planned from the new filesystem tree and the blocks written by each
 * transaction (see kernel/fs/btrfs/btrfs_commit.c). The allocator's transaction
 * log exposes the allocations and frees so the extent tree can be cross-checked
 * before the commit.
 *
 * The state block is journaled together with the tree blocks, which makes the
 * cursor, free list, inode counter and generation durable at the same commit
 * point as the tree itself. Images without this block (including mkfs.btrfs
 * output) mount read-only. */
#define BTRFS_ALLOC_MAGIC "NVTALLOC"
#define BTRFS_ALLOC_VERSION 2u
#define BTRFS_ALLOC_STATE_OFFSET 0x230000ULL
#define BTRFS_ALLOC_STATE_SIZE 4096
/* Size of the persisted free[] words. Version 2 stores two words per range
 * (start, block count), so this many words hold 250 coalesced ranges. */
#define BTRFS_ALLOC_MAX_FREE 500
#define BTRFS_ALLOC_MAX_RANGES (BTRFS_ALLOC_MAX_FREE / 2)

typedef struct {
    uint8_t  magic[8];
    uint32_t version;
    uint32_t free_count;    /* number of (start, blocks) pairs in free[] */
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

/* Trial planning checkpoint: nested planning walks may allocate tree blocks
 * and queue frees to discover the exact layout, then restore the allocator and
 * transaction logs before the real mutation. Only one planning checkpoint is
 * active at a time and it does not replace the transaction snapshot. */
int btrfs_alloc_plan_checkpoint(void);
void btrfs_alloc_plan_restore(void);

/* Allocate/free one 4 KiB block in the allocator's chunk. Freeing a block that
 * is outside the chunk is a no-op so unlinking a file whose data lives in
 * another chunk does not fail the whole operation. */
int btrfs_alloc_block(uint64_t* logical_out);
int btrfs_alloc_free(uint64_t logical);

/* Allocate `blocks` contiguous 4 KiB blocks. The append cursor is preferred
 * because it keeps a file's data physically sequential; otherwise a free range
 * large enough for the whole run is used. A run lets one file extent describe
 * many data blocks. */
int btrfs_alloc_run(uint32_t blocks, uint64_t* logical_out);

/* Transaction allocation/free log, used by the extent-tree update. Data runs
 * (btrfs_alloc_run) and metadata blocks (btrfs_alloc_block) are both recorded;
 * frees record every requested range, including blocks outside the allocator's
 * chunk. Entries are valid until prepare_commit()/finish()/rollback(). */
#define BTRFS_ALLOC_TXN_MAX 1024
uint32_t btrfs_alloc_txn_alloc_count(void);
int btrfs_alloc_txn_alloc_at(uint32_t index, uint64_t* start, uint32_t* blocks,
                             int* is_data);
uint32_t btrfs_alloc_txn_free_count(void);
int btrfs_alloc_txn_free_at(uint32_t index, uint64_t* start, uint32_t* blocks);

/* Logical start/length of the chunk this allocator manages (the mixed chunk). */
uint64_t btrfs_alloc_chunk_logical(void);
uint64_t btrfs_alloc_chunk_length(void);

/* Release a byte range of whole 4 KiB blocks. The range is coalesced with the
 * persisted free list at commit time; a range that ends at the append cursor
 * is folded back into the cursor then, so allocations made earlier in the same
 * transaction can never reuse blocks that the old tree still references. */
int btrfs_alloc_free_range(uint64_t logical, uint32_t bytes);

/* Merge deferred frees into the persisted free list, fold tail ranges back
 * into the cursor and update bytes_used. Called once, after the tree blocks are
 * journaled and before serializing. The transaction stays open so a failure
 * before the journal commit point can still roll the allocator back. */
int btrfs_alloc_prepare_commit(void);

/* Close a transaction that reached the journal commit point. */
void btrfs_alloc_finish(void);

/* Serialize the committed state into a 4096-byte journal payload. */
int btrfs_alloc_serialize(uint8_t out[BTRFS_ALLOC_STATE_SIZE]);

uint64_t btrfs_alloc_next_inode(void);
uint64_t btrfs_alloc_next_dir_index(void);
uint64_t btrfs_alloc_bytes_used(void);

#endif
