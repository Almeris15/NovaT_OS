#ifndef HEAP_H
#define HEAP_H

#include <stdint.h>

/* Heap accounting and integrity diagnostics. `live_bytes` counts requested
 * bytes of live allocations; `free_blocks`/`largest_free_block` describe the
 * free-list fragmentation. The canary is enabled in DEBUG_BUILD and in the
 * MEMORY_TEST profile (to exercise the detection path). */
typedef struct {
    uint32_t total_bytes;
    uint32_t used_bytes;       /* allocated block bytes including headers */
    uint32_t free_bytes;       /* total_bytes - used_bytes */
    uint32_t live_blocks;      /* outstanding allocations (leak accounting) */
    uint32_t live_bytes;       /* requested bytes held by live allocations */
    uint32_t total_blocks;     /* allocated + free blocks in the arena */
    uint32_t free_blocks;
    uint32_t largest_free_block;
    uint32_t total_allocations;
    uint32_t total_frees;
} heap_stats_t;

void heap_init(void);
void* malloc(uint32_t size);
void free(void* ptr);
void* realloc(void* ptr, uint32_t size);
void heap_get_stats(uint32_t* used, uint32_t* free_out);
void heap_get_stats_ex(heap_stats_t* out);
/* Walk the arena and return the number of integrity problems found (block
 * header/contiguity/accounting mismatches and, when enabled, canary hits). */
uint32_t heap_check_integrity(void);
int heap_canary_enabled(void);

#if MEMORY_TEST
/* Test-only deterministic allocation failure injection. The next `allocations`
 * calls to malloc() succeed and the one after that returns NULL; 0 fails the
 * next call. Only built in the MEMORY_TEST profile. */
void heap_test_fail_after(int allocations);
void heap_test_clear_failure(void);
int heap_test_corrupt_canary(void* ptr);
#endif

#endif
