#include <stdint.h>
#include <string.h>
#include <drivers/serial.h>

/* Simple Heap Allocator using first-fit algorithm */

#define HEAP_START      0xFFFF800001000000  /* 1 GB virtual offset from kernel start */
#define HEAP_SIZE       (4 * 1024 * 1024)   /* 4 MB heap */
#define HEAP_MIN_BLOCK  32                  /* Minimum allocation size */

/* Block header */
typedef struct block {
    uint32_t size;          /* Size including header */
    uint32_t free;          /* 1 if free, 0 if allocated */
    struct block* next;     /* Next block in list */
} block_t;

static block_t* heap_start = (block_t*)HEAP_START;
static uint32_t heap_used = 0;

/* Initialize heap with one large free block */
void heap_init(void) {
    serial_puts("[heap] heap_init start\n");
    heap_start->size = HEAP_SIZE;
    heap_start->free = 1;
    heap_start->next = 0;
    /* No allocations yet */
    heap_used = 0;
    serial_puts("[heap] heap_init done\n");
}

/* Allocate memory */
void* malloc(uint32_t size) {
    if (size == 0) return 0;
    
    /* Align to 8 bytes */
    size = (size + 7) & ~7;
    uint32_t needed = size + sizeof(block_t);
    
    /* Find first free block */
    block_t* block = heap_start;
    while (block) {
        if (block->free && block->size >= needed) {
            /* Split block if there's enough space */
            if (block->size > needed + HEAP_MIN_BLOCK) {
                block_t* next = (block_t*)((uint8_t*)block + needed);
                next->size = block->size - needed;
                next->free = 1;
                next->next = block->next;
                
                block->size = needed;
                block->next = next;
            }
            
            block->free = 0;
            heap_used += needed;
            return (void*)((uint8_t*)block + sizeof(block_t));
        }
        block = block->next;
    }
    
    return 0; /* Out of memory */
}

/* Free memory */
void free(void* ptr) {
    if (!ptr) return;
    
    block_t* block = (block_t*)((uint8_t*)ptr - sizeof(block_t));
    /* Only update accounting if block was previously allocated */
    if (!block->free) {
        if (heap_used >= block->size) heap_used -= block->size;
        else heap_used = 0;
    }
    block->free = 1;
    
    /* Coalesce with next block if free */
    if (block->next && block->next->free) {
        block->size += block->next->size;
        block->next = block->next->next;
    }
    
    /* Coalesce with previous block if free (linear search, could optimize) */
    block_t* prev = heap_start;
    while (prev && prev->next != block) {
        prev = prev->next;
    }
    
    if (prev && prev->free) {
        prev->size += block->size;
        prev->next = block->next;
    }
}

/* Realloc */
void* realloc(void* ptr, uint32_t size) {
    if (!ptr) return malloc(size);
    if (size == 0) {
        free(ptr);
        return 0;
    }
    
    block_t* block = (block_t*)((uint8_t*)ptr - sizeof(block_t));
    uint32_t old_size = block->size - sizeof(block_t);
    
    if (size <= old_size) {
        return ptr; /* Keep as is */
    }
    
    void* new_ptr = malloc(size);
    if (new_ptr) {
        memcpy(new_ptr, ptr, old_size);
        free(ptr);
    }
    return new_ptr;
}

/* Get heap usage stats */
void heap_get_stats(uint32_t* used, uint32_t* free_out) {
    if (used) *used = heap_used;
    if (free_out) *free_out = (HEAP_SIZE > heap_used) ? (HEAP_SIZE - heap_used) : 0;
}
