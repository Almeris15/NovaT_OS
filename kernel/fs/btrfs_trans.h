#ifndef _BTRANS_H
#define _BTRANS_H

#include <stdint.h>

/* WAL (Write-Ahead Logging) */
int btrfs_wal_begin(uint64_t bytenr, const void* old_data, const void* new_data);
int btrfs_wal_commit(void);
void btrfs_wal_abort(void);

/* Extent Allocation */
uint64_t btrfs_alloc_extent(uint64_t min_blocks, uint64_t* out_blocknr);
void btrfs_free_extent(uint64_t blocknr);

/* Superblock generation management */
void btrfs_update_generation(void);

#endif