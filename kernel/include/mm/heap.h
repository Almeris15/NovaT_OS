#ifndef HEAP_H
#define HEAP_H

#include <stdint.h>

void heap_init(void);
void* malloc(uint32_t size);
void free(void* ptr);
void* realloc(void* ptr, uint32_t size);
void heap_get_stats(uint32_t* used, uint32_t* free_out);

#if MEMORY_TEST
/* Test-only deterministic allocation failure injection. The next `allocations`
 * calls to malloc() succeed and the one after that returns NULL; 0 fails the
 * next call. Only built in the MEMORY_TEST profile. */
void heap_test_fail_after(int allocations);
void heap_test_clear_failure(void);
#endif

#endif
