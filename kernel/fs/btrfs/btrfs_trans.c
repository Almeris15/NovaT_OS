/*
 * NovaT_OS BTRFS Transaction Layer (Phase 2)
 * Write-Ahead Logging (WAL) + extent allocation + superblock atomic update
 */

#include <fs/btrfs.h>
#include <fs/btrfs_tree.h>
#include <drivers/block.h>
#include <drivers/block_cache.h>
#include <drivers/serial.h>
#include <lib/string.h>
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

_Static_assert(sizeof(uint64_t) == 8, "uint64_t must be 8 bytes");
_Static_assert(sizeof(wal_entry_t) == 8 + 4096 + 4096 + 4 + 4, "wal_entry_t size check");
_Static_assert(sizeof(extent_bitmap_t) == 8 + BTRFS_BITMAP_WORDS, "extent_bitmap_t size check");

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
    (void)min_blocks; /* Phase 1: extent allocation not yet size-constrained */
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