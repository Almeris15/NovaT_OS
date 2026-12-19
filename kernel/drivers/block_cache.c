#include <drivers/block_cache.h>
#include <drivers/block.h>
#include <drivers/serial.h>
#include <mm/heap.h>
#include <lib/string.h>
#include <task/io_lock.h>

typedef struct {
    char device[32];
    uint32_t lba;
    uint8_t data[BLOCK_CACHE_SECTOR_SIZE];
    uint32_t flags;  /* CACHE_FLAG_* */
    uint32_t last_access;  /* For LRU */
} cache_entry_t;

static cache_entry_t cache[BLOCK_CACHE_SIZE];
static uint32_t access_counter = 0;
static uint32_t cache_hits = 0;
static uint32_t cache_misses = 0;

void block_cache_init(void) {
    memset(cache, 0, sizeof(cache));
    access_counter = 0;
    cache_hits = 0;
    cache_misses = 0;
    serial_puts("[bcache] Block cache initialized\n");
}

/* Find cache entry for device/LBA, return index or -1 if not found */
static int cache_find(const char* device, uint32_t lba) {
    for (int i = 0; i < BLOCK_CACHE_SIZE; i++) {
        if ((cache[i].flags & CACHE_FLAG_VALID) &&
            strcmp(cache[i].device, device) == 0 &&
            cache[i].lba == lba) {
            return i;
        }
    }
    return -1;
}

/* Find empty or LRU entry for eviction */
static int cache_find_victim(void) {
    /* First, try to find an invalid entry */
    for (int i = 0; i < BLOCK_CACHE_SIZE; i++) {
        if (!(cache[i].flags & CACHE_FLAG_VALID)) {
            return i;
        }
    }
    /* All entries valid - find LRU */
    uint32_t oldest = cache[0].last_access;
    int victim = 0;
    for (int i = 1; i < BLOCK_CACHE_SIZE; i++) {
        if (cache[i].last_access < oldest) {
            oldest = cache[i].last_access;
            victim = i;
        }
    }
    return victim;
}

/* Write back dirty entry to device */
static int cache_writeback(int index) {
    if (!(cache[index].flags & CACHE_FLAG_DIRTY)) return 0;

    if (block_write(cache[index].device, cache[index].lba, 1, cache[index].data) > 0) {
        cache[index].flags &= ~CACHE_FLAG_DIRTY;
        serial_printf("[bcache] Writeback: %s LBA %u\n", cache[index].device, cache[index].lba);
        return 0;
    }
    serial_printf("[bcache] Writeback FAILED: %s LBA %u\n", cache[index].device, cache[index].lba);
    return -1;
}

int block_cache_read(const char* device, uint32_t lba, void* buffer) {
    if (!device || !buffer) return -1;
    io_lock();
    
    access_counter++;
    int index = cache_find(device, lba);
    
    if (index >= 0) {
        /* Cache hit */
        cache[index].last_access = access_counter;
        cache_hits++;
        memcpy(buffer, cache[index].data, BLOCK_CACHE_SECTOR_SIZE);
        io_unlock();
        return BLOCK_CACHE_SECTOR_SIZE;
    }
    
    /* Cache miss - read from device */
    cache_misses++;
    
    int dev_result = block_read(device, lba, 1, buffer);
    if (dev_result <= 0) {
        io_unlock();
        return dev_result;
    }
    
    /* Store in cache */
    index = cache_find_victim();
    
    /* Write back if dirty. Do not evict a dirty entry whose writeback failed,
     * otherwise the only copy of that sector is silently lost. */
    if (cache[index].flags & CACHE_FLAG_DIRTY) {
        if (cache_writeback(index) != 0) {
            io_unlock();
            return -1;
        }
    }
    
    strncpy(cache[index].device, device, sizeof(cache[index].device) - 1);
    cache[index].device[sizeof(cache[index].device) - 1] = '\0';
    cache[index].lba = lba;
    memcpy(cache[index].data, buffer, BLOCK_CACHE_SECTOR_SIZE);
    cache[index].flags = CACHE_FLAG_VALID;
    cache[index].last_access = access_counter;
    io_unlock();
    
    return BLOCK_CACHE_SECTOR_SIZE;
}

int block_cache_write(const char* device, uint32_t lba, const void* buffer) {
    if (!device || !buffer) return -1;
    io_lock();
    
    access_counter++;
    int index = cache_find(device, lba);
    
    if (index >= 0) {
        /* Cache hit - update data, mark dirty */
        memcpy(cache[index].data, buffer, BLOCK_CACHE_SECTOR_SIZE);
        cache[index].flags |= CACHE_FLAG_DIRTY | CACHE_FLAG_VALID;
        cache[index].last_access = access_counter;
        io_unlock();
        return BLOCK_CACHE_SECTOR_SIZE;
    }
    
    /* Cache miss - allocate new entry */
    cache_misses++;
    
    index = cache_find_victim();
    
    /* Write back if dirty, and keep the entry if the writeback fails. */
    if (cache[index].flags & CACHE_FLAG_DIRTY) {
        if (cache_writeback(index) != 0) {
            io_unlock();
            return -1;
        }
    }
    
    strncpy(cache[index].device, device, sizeof(cache[index].device) - 1);
    cache[index].device[sizeof(cache[index].device) - 1] = '\0';
    cache[index].lba = lba;
    memcpy(cache[index].data, buffer, BLOCK_CACHE_SECTOR_SIZE);
    cache[index].flags = CACHE_FLAG_VALID | CACHE_FLAG_DIRTY;
    cache[index].last_access = access_counter;
    io_unlock();
    
    return BLOCK_CACHE_SECTOR_SIZE;
}

int block_cache_sync(const char* device) {
    if (!device) return -1;
    io_lock();

    int synced = 0;
    int failed = 0;
    for (int i = 0; i < BLOCK_CACHE_SIZE; i++) {
        if ((cache[i].flags & CACHE_FLAG_VALID) &&
            (cache[i].flags & CACHE_FLAG_DIRTY) &&
            strcmp(cache[i].device, device) == 0) {
            if (cache_writeback(i) == 0) {
                synced++;
            } else {
                failed = 1;
            }
        }
    }

    /* Push the device's own write cache to the medium as well. */
    if (failed || block_sync(device) != 0) {
        serial_printf("[bcache] Device sync FAILED: %s\n", device);
        io_unlock();
        return -1;
    }
    io_unlock();
    return synced;
}

void block_cache_invalidate(const char* device) {
    if (!device) return;
    io_lock();
    
    for (int i = 0; i < BLOCK_CACHE_SIZE; i++) {
        if ((cache[i].flags & CACHE_FLAG_VALID) &&
            strcmp(cache[i].device, device) == 0) {
            /* Write back if dirty. If the writeback fails, keep the entry
             * (including its dirty flag) rather than dropping the data. */
            if ((cache[i].flags & CACHE_FLAG_DIRTY) &&
                cache_writeback(i) != 0) {
                continue;
            }
            cache[i].flags = 0;
        }
    }
    io_unlock();
}

void block_cache_get_stats(uint32_t* hits, uint32_t* misses, uint32_t* dirty_count) {
    io_lock();
    if (hits) *hits = cache_hits;
    if (misses) *misses = cache_misses;
    
    if (dirty_count) {
        uint32_t count = 0;
        for (int i = 0; i < BLOCK_CACHE_SIZE; i++) {
            if ((cache[i].flags & CACHE_FLAG_VALID) && (cache[i].flags & CACHE_FLAG_DIRTY)) {
                count++;
            }
        }
        *dirty_count = count;
    }
    io_unlock();
}