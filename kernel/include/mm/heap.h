#ifndef HEAP_H
#define HEAP_H

#include <stdint.h>

void heap_init(void);
void* malloc(uint32_t size);
void free(void* ptr);
void* realloc(void* ptr, uint32_t size);
void heap_get_stats(uint32_t* used, uint32_t* free_out);

#endif
