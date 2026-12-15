#include <stdint.h>
#include <lib/string.h>
#include <drivers/serial.h>

/* Simple Heap Allocator using first-fit algorithm */

/* The direct map covers physical 0..4 GiB at KERNEL_BASE, so the heap must
 * live above that window. Placing it inside the direct map lets any
 * `paddr + KERNEL_BASE` alias of a heap frame in that range (notably
 * physical 16 MiB, which previously backed the heap) silently overwrite the
 * heap itself. Keep the arena immediately after the direct map. */
#define HEAP_START      0xFFFF800100000000ULL  /* KERNEL_BASE + 4 GiB */
#define HEAP_SIZE       (4 * 1024 * 1024)   /* 4 MB heap */
#define HEAP_MIN_BLOCK  32                  /* Minimum allocation size */
#define HEAP_MAGIC      0x4E4F5641U         /* "NOVA" block marker */

/* Block header */
typedef struct block {
    uint32_t magic;         /* HEAP_MAGIC for a live block header */
    uint32_t size;          /* Size including header */
    uint32_t free;          /* 1 if free, 0 if allocated */
    struct block* next;     /* Next block in list */
} block_t;

static block_t* heap_start = (block_t*)HEAP_START;
static uint32_t heap_used = 0;

#if MEMORY_TEST
/* Test-only fail-after counter. -1 disables injection; 0 fails the next
 * allocation, n > 0 allows n allocations before the next failure. */
static int heap_fail_countdown = -1;

void heap_test_fail_after(int allocations) {
    heap_fail_countdown = allocations < 0 ? 0 : allocations;
}

void heap_test_clear_failure(void) {
    heap_fail_countdown = -1;
}

static int heap_should_fail(void) {
    if (heap_fail_countdown < 0) return 0;
    if (heap_fail_countdown == 0) return 1;
    heap_fail_countdown--;
    return 0;
}
#endif

/* Initialize heap with one large free block */
void heap_init(void) {
    serial_puts("[heap] heap_init start\n");
    heap_start->magic = HEAP_MAGIC;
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

#if MEMORY_TEST
    if (heap_should_fail()) return 0;
#endif
    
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
                next->magic = HEAP_MAGIC;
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

/* Free memory. Invalid pointers and duplicate frees are ignored instead of
 * corrupting the heap, so a buggy or hostile caller cannot bring down the
 * kernel with a malformed free. */
void free(void* ptr) {
    if (!ptr) return;

    uintptr_t address = (uintptr_t)ptr;
    if (address < HEAP_START + sizeof(block_t) ||
        address >= HEAP_START + HEAP_SIZE ||
        (address & 7U) != 0) {
        serial_puts("[heap] invalid free ignored\n");
        return;
    }

    block_t* block = (block_t*)((uint8_t*)ptr - sizeof(block_t));
    if (block->magic != HEAP_MAGIC ||
        block->size < sizeof(block_t) ||
        block->size > HEAP_SIZE) {
        serial_puts("[heap] invalid free ignored\n");
        return;
    }
    if (block->free) {
        serial_puts("[heap] duplicate free ignored\n");
        return;
    }

    if (heap_used >= block->size) heap_used -= block->size;
    else heap_used = 0;
    block->free = 1;

    /* Coalesce with next block if free */
    if (block->next && block->next->magic == HEAP_MAGIC &&
        block->next->free) {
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
