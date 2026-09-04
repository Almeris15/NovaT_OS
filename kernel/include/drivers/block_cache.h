#ifndef _BLOCK_CACHE_H
#define _BLOCK_CACHE_H

#include <stdint.h>
#include "block.h"

/* Block cache - LRU cache for block device sectors */

#define BLOCK_CACHE_SIZE      64       /* Number of cached sectors */
#define BLOCK_CACHE_SECTOR_SIZE 512    /* Sector size in bytes */

/* Cache entry flags */
#define CACHE_FLAG_DIRTY      (1 << 0)  /* Needs write-back */
#define CACHE_FLAG_VALID      (1 << 1)  /* Contains valid data */

/* Initialize block cache */
void block_cache_init(void);

/* Read sector from cache (reads from device on miss) */
int block_cache_read(const char* device, uint32_t lba, void* buffer);

/* Write sector to cache (marks dirty, writes back later) */
int block_cache_write(const char* device, uint32_t lba, const void* buffer);

/* Flush all dirty cache entries to device */
int block_cache_sync(const char* device);

/* Invalidate cache entries for a device */
void block_cache_invalidate(const char* device);

/* Get cache statistics */
void block_cache_get_stats(uint32_t* hits, uint32_t* misses, uint32_t* dirty_count);

#endif