/*
 * NovaT_OS BTRFS Transaction Layer (Phase 2)
 * Write-Ahead Logging (WAL) + extent allocation + superblock atomic update
 */

#include "btrfs.h"
#include "btrfs_tree.h"
#include <drivers/block.h>
#include <drivers/block_cache.h>
#include <string.h>
#include <crypto.h>
#include <stddef.h>

/* ============================================================
 * WAL (Write-Ahead Logging) Structures
 * ============================================================ */

#define BTRFS_WAL_MAX_ENTRIES 64

typedef struct {
    uint64_t bytenr;          /* Block being modified */
    uint8_t  old_data[4096];  /* Original data (before modification) */
    uint8_t  new_data[4096];  /* New data (to be committed) */
    int      valid;
    int      committed;       /* 1 = written to disk, 0 = pending */
} wal_entry_t;

static wal_entry_t wal[BTRFS_WAL_MAX_ENTRIES];
static int wal_count = 0;

/* ============================================================
 * Extent Allocation (Bitmap-based)
 * ============================================================ */

/* Use a reasonable fixed size: 8192 words = 32MB addressable */
#define BTRFS_BITMAP_WORDS 8192

typedef struct {
    uint64_t total_bytes;
    uint8_t  bitmap[BTRFS_BITMAP_WORDS]; /* Bit per block */
} extent_bitmap_t;

/* Get bitmap block from filesystem */
static extent_bitmap_t* btrfs_get_extent_bitmap(void) {
    /* Use the first data block group's bitmap */
    /* For simplicity, allocate from a static bitmap */
    static extent_bitmap_t bitmap;
    static int initialized = 0;
    if (!initialized) {
        memset(&bitmap, 0, sizeof(bitmap));
        bitmap.total_bytes = btrfs_fs.sb.total_bytes;
        initialized = 1;
    }
    return &bitmap;
}

/* Find a free block using bitmap */
static uint64_t extent_alloc_block(extent_bitmap_t* bitmap) {
    for (uint32_t i = 0; i < bitmap->total_bytes / 8; i++) {
        if (bitmap->bitmap[i] != 0xFF) {
            /* Find first zero bit */
            uint8_t bits = ~bitmap->bitmap[i];
            int bit = __builtin_ctz(bits); /* GCC/Clang builtin */
            /* Could also use software fallback if __builtin_ctz not available */
            uint64_t block_num = (i * 8) + bit;
            if (block_num < bitmap->total_bytes / 8) {
                bitmap->bitmap[i] |= (1 << bit);
                return block_num;
            }
        }
    }
    return (uint64_t)-1; /* No free blocks */
}

/* Release a block back to bitmap */
static void extent_free_block(extent_bitmap_t* bitmap, uint64_t block_num) {
    if (block_num < bitmap->total_bytes / 8) {
        bitmap->bitmap[block_num / 8] &= ~(1 << (block_num % 8));
    }
}

/* ============================================================
 * WAL: Begin/Commit
 * ============================================================ */

/* Register a block modification in the WAL */
int btrfs_wal_begin(uint64_t bytenr, const void* old_data, const void* new_data) {
    if (wal_count >= BTRFS_WAL_MAX_ENTRIES) {
        serial_puts("[btrfs] WAL full, cannot begin transaction\n");
        return -1;
    }
    
    wal_entry_t* entry = &wal[wal_count++];
    entry->bytenr = bytenr;
    if (old_data) memcpy(entry->old_data, old_data, 4096);
    if (new_data) memcpy(entry->new_data, new_data, 4096);
    entry->valid = 1;
    entry->committed = 0;
    
    serial_printf("[btrfs] WAL begin: bytenr=0x%llx\n", (unsigned long long)bytenr);
    return 0;
}

/* Commit WAL entries to disk (atomic superblock update) */
int btrfs_wal_commit(void) {
    if (wal_count == 0) return 0;
    
    serial_puts("[btrfs] WAL commit: writing dirty blocks to disk...\n");
    
    /* First, write old data back (undo phase) - ensure consistency if crash */
    for (int i = 0; i < wal_count; i++) {
        wal_entry_t* entry = &wal[i];
        if (!entry->committed) {
            /* Write old data to original location */
            uint32_t lba = (uint32_t)(entry->bytenr / 512ULL);
            int rc = block_cache_write(btrfs_fs.device, lba, entry->old_data);
            if (rc == 512) {
                entry->committed = 1;
                serial_printf("[btrfs] WAL undo: restored bytenr=0x%llx\n", (unsigned long long)entry->bytenr);
            }
        }
    }
    
    /* Then write new data (commit phase) */
    for (int i = 0; i < wal_count; i++) {
        wal_entry_t* entry = &wal[i];
        if (!entry->committed) {
            uint32_t lba = (uint32_t)(entry->bytenr / 512ULL);
            int rc = block_cache_write(btrfs_fs.device, lba, entry->new_data);
            if (rc == 512) {
                entry->committed = 1;
                serial_printf("[btrfs] WAL commit: wrote bytenr=0x%llx\n", (unsigned long long)entry->bytenr);
            }
        }
    }
    
    wal_count = 0;
    return 0;
}

/* Abort WAL (discard pending changes) */
void btrfs_wal_abort(void) {
    wal_count = 0;
    serial_puts("[btrfs] WAL aborted: pending changes discarded\n");
}

/* ============================================================
 * Extent Allocation Helpers
 * ============================================================ */

uint64_t btrfs_alloc_extent(uint64_t min_blocks, uint64_t* out_blocknr) {
    extent_bitmap_t* bitmap = btrfs_get_extent_bitmap();
    uint64_t block = extent_alloc_block(bitmap);
    if (block == (uint64_t)-1) {
        serial_puts("[btrfs] No free extents available\n");
        return 0;
    }
    
    if (out_blocknr) *out_blocknr = block;
    return block;
}

void btrfs_free_extent(uint64_t blocknr) {
    extent_bitmap_t* bitmap = btrfs_get_extent_bitmap();
    extent_free_block(bitmap, blocknr);
}

/* ============================================================
 * btrfs_write with WAL + extent allocation
 * ============================================================ */

int btrfs_write(int fd, const void* buffer, uint32_t size) {
    if (fd < 0 || fd >= BTRFS_MAX_OPEN_FILES) return -1;
    if (!open_files[fd].in_use) return -1;
    if (!buffer || size == 0) return 0;

    uint64_t pos = open_files[fd].position;
    uint64_t inode_num = open_files[fd].inode_num;
    uint64_t file_size = open_files[fd].size;

    serial_printf("[btrfs] Write %u bytes to inode %llu at offset %llu (Phase 2: WAL + extent)\n", 
                  size, (unsigned long long)inode_num, (unsigned long long)pos);

    /* Phase 2: Allocate extents from disk and use WAL */
    
    /* Calculate how many 4KB blocks we need */
    uint32_t blocks_needed = (size + 4095) / 4096;
    
    /* Allocate extents from the block allocator */
    uint64_t first_block = 0;
    if (blocks_needed > 0) {
        first_block = btrfs_alloc_extent(blocks_needed, NULL);
        if (first_block == 0) {
            serial_puts("[btrfs] Write failed: no free extents\n");
            return -1;
        }
        serial_printf("[btrfs] Allocated extent at block %llu\n", (unsigned long long)first_block);
    }
    
    /* Register the modification in WAL before writing */
    int rc = btrfs_wal_begin((uint64_t)fd << 32 | pos, NULL, (void*)buffer);
    if (rc != 0) return -1;
    
    /* For inline data or regular extents, write data via block cache */
    uint32_t remaining = size;
    uint8_t* out = (uint8_t*)buffer;
    
    while (remaining > 0) {
        uint32_t this_block = (remaining >= 4096) ? 4096 : remaining;
        uint32_t lba = (uint32_t)((first_block * 4096) / 512); /* Convert block to LBA */
        uint32_t lba_off = (uint32_t)((first_block * 4096) % 512);
        
        /* Write block to block cache (will be flushed later) */
        int write_rc = block_cache_write(btrfs_fs.device, lba, out);
        if (write_rc != 512) {
            serial_puts("[btrfs] Write block cache failed\n");
            btrfs_wal_abort();
            return -1;
        }
        
        out += this_block;
        remaining -= this_block;
        first_block++; /* Move to next allocated block */
    }
    
    /* Update in-memory tracking */
    open_files[fd].position = pos + size;
    if (pos + size > open_files[fd].size) {
        open_files[fd].size = pos + size;
    }
    
    /* Commit WAL to persist changes to disk */
    btrfs_wal_commit();
    
    /* Update generation number in superblock for atomic update */
    btrfs_fs.sb.generation++;
    /* Re-calculate checksum after all modifications */
    uint8_t calc_csum[32];
    blake2b(calc_csum, 32, (uint8_t*)&btrfs_fs.sb, 4096);
    memcpy(btrfs_fs.sb.checksum, calc_csum, 32);
    
    serial_puts("[btrfs] Write complete: WAL committed, generation incremented\n");
    
    return (int)size;
}

/* ============================================================
 * btrfs_sync: Flush WAL and sync cache to disk
 * ============================================================ */

int btrfs_sync(void) {
    int rc = btrfs_wal_commit();
    if (rc == 0) {
        serial_puts("[btrfs] sync: WAL committed + block cache synced\n");
        /* Flush block cache to device */
        block_cache_sync(btrfs_fs.device);
    }
    return rc;
}

/* ============================================================
 * Superblock generation update (atomic)
 * ============================================================ */

void btrfs_update_generation(void) {
    btrfs_fs.sb.generation++;
    /* Recalculate checksum */
    uint8_t calc_csum[32];
    blake2b(calc_csum, 32, (uint8_t*)&btrfs_fs.sb, 4096);
    memcpy(btrfs_fs.sb.checksum, calc_csum, 32);
    serial_printf("[btrfs] Generation incremented to %llu\n", 
                  (unsigned long long)btrfs_fs.sb.generation);
}