#ifndef _MM_FRAME_H
#define _MM_FRAME_H

#include <stdint.h>

/* Physical frame allocator - public API */

#define PAGE_SIZE 4096

typedef uint64_t paddr_t;
typedef uint64_t vaddr_t;

typedef struct {
    paddr_t addr;
} phys_frame_t;

/* Initialize frame allocator with memory map */
void frame_init(void* mem_map, uint64_t mem_map_size, uint64_t desc_size);

/* Allocate a single physical frame */
phys_frame_t frame_alloc(void);

/* Free a physical frame */
void frame_free(phys_frame_t frame);

/* Allocate multiple contiguous frames */
int frame_alloc_contiguous(size_t count, phys_frame_t* frames_out);

/* Get total/available memory */
uint64_t frame_total_memory(void);
uint64_t frame_available_memory(void);

#endif