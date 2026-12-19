#include <stdint.h>
#include <lib/string.h>
#include <drivers/serial.h>
#include <mm/heap.h>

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

#if defined(DEBUG_BUILD) || MEMORY_TEST
#define HEAP_CANARY_BYTES 8
#define HEAP_CANARY_WORD  0xC0DEC0DE5A5A5A5AULL
#else
#define HEAP_CANARY_BYTES 0
#define HEAP_CANARY_WORD  0ULL
#endif

/* Block header */
typedef struct block {
    uint32_t magic;         /* HEAP_MAGIC for a live block header */
    uint32_t size;          /* Size including header */
    uint32_t free;          /* 1 if free, 0 if allocated */
    uint32_t requested;     /* Requested payload bytes for live blocks */
    struct block* next;     /* Next block in list */
} block_t;

static block_t* heap_start = (block_t*)HEAP_START;
static uint32_t heap_used = 0;
static uint32_t heap_live_blocks = 0;
static uint32_t heap_live_bytes = 0;
static uint32_t heap_total_allocations = 0;
static uint32_t heap_total_frees = 0;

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

static uint64_t* heap_canary_location(block_t* block) {
#if HEAP_CANARY_BYTES > 0
    return (uint64_t*)((uint8_t*)block + block->size - HEAP_CANARY_BYTES);
#else
    (void)block;
    return NULL;
#endif
}

int heap_canary_enabled(void) {
    return HEAP_CANARY_BYTES > 0 ? 1 : 0;
}

/* Initialize heap with one large free block */
void heap_init(void) {
    serial_puts("[heap] heap_init start\n");
    heap_start->magic = HEAP_MAGIC;
    heap_start->size = HEAP_SIZE;
    heap_start->free = 1;
    heap_start->requested = 0;
    heap_start->next = 0;
    /* No allocations yet */
    heap_used = 0;
    heap_live_blocks = 0;
    heap_live_bytes = 0;
    heap_total_allocations = 0;
    heap_total_frees = 0;
    serial_puts("[heap] heap_init done\n");
}

/* Allocate memory */
void* malloc(uint32_t size) {
    if (size == 0) return 0;

#if MEMORY_TEST
    if (heap_should_fail()) return 0;
#endif

    uint32_t requested = size;
    /* Align to 8 bytes */
    size = (size + 7) & ~7U;
    uint32_t needed = size + (uint32_t)sizeof(block_t) + HEAP_CANARY_BYTES;
    if (needed < size) return 0;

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
                next->requested = 0;
                next->next = block->next;

                block->size = needed;
                block->next = next;
            }

            block->free = 0;
            block->requested = requested;
            heap_used += block->size;
            heap_live_blocks++;
            heap_live_bytes += requested;
            heap_total_allocations++;
            if (HEAP_CANARY_BYTES > 0) {
                *heap_canary_location(block) = HEAP_CANARY_WORD;
            }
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
        block->size < sizeof(block_t) + HEAP_CANARY_BYTES ||
        block->size > HEAP_SIZE) {
        serial_puts("[heap] invalid free ignored\n");
        return;
    }
    if (block->free) {
        serial_puts("[heap] duplicate free ignored\n");
        return;
    }
    if (HEAP_CANARY_BYTES > 0 &&
        *heap_canary_location(block) != HEAP_CANARY_WORD) {
        serial_puts("[heap] canary corruption detected on free\n");
    }

    if (heap_used >= block->size) heap_used -= block->size;
    else heap_used = 0;
    if (heap_live_blocks > 0) heap_live_blocks--;
    if (heap_live_bytes >= block->requested) heap_live_bytes -= block->requested;
    else heap_live_bytes = 0;
    heap_total_frees++;
    block->requested = 0;
    block->free = 1;

    /* Coalesce with next block if free */
    if (block->next && block->next->magic == HEAP_MAGIC &&
        block->next->free) {
        block_t* next = block->next;
        block->size += next->size;
        block->next = next->next;
        next->magic = 0;
    }

    /* Coalesce with previous block if free (linear search, could optimize) */
    block_t* prev = heap_start;
    while (prev && prev->next != block) {
        prev = prev->next;
    }

    if (prev && prev->free) {
        prev->size += block->size;
        prev->next = block->next;
        block->magic = 0;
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
    if (block->magic != HEAP_MAGIC || block->free ||
        block->size < sizeof(block_t) + HEAP_CANARY_BYTES) {
        return 0;
    }
    uint32_t usable = block->size - (uint32_t)sizeof(block_t) - HEAP_CANARY_BYTES;
    uint32_t old_requested = block->requested;

    if (size <= usable) {
        if (size > old_requested) heap_live_bytes += size - old_requested;
        else heap_live_bytes -= old_requested - size;
        block->requested = size;
        return ptr;
    }

    void* new_ptr = malloc(size);
    if (new_ptr) {
        uint32_t copy = old_requested < size ? old_requested : size;
        if (copy > usable) copy = usable;
        memcpy(new_ptr, ptr, copy);
        free(ptr);
    }
    return new_ptr;
}

/* Get heap usage stats */
void heap_get_stats(uint32_t* used, uint32_t* free_out) {
    if (used) *used = heap_used;
    if (free_out) *free_out = (HEAP_SIZE > heap_used) ? (HEAP_SIZE - heap_used) : 0;
}

void heap_get_stats_ex(heap_stats_t* out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    out->total_bytes = HEAP_SIZE;
    out->used_bytes = heap_used;
    out->free_bytes = (HEAP_SIZE > heap_used) ? (HEAP_SIZE - heap_used) : 0;
    out->live_blocks = heap_live_blocks;
    out->live_bytes = heap_live_bytes;
    out->total_allocations = heap_total_allocations;
    out->total_frees = heap_total_frees;

    uint32_t blocks = 0;
    uint32_t free_blocks = 0;
    uint32_t largest_free = 0;
    block_t* block = heap_start;
    while (block && blocks < HEAP_SIZE / HEAP_MIN_BLOCK + 2) {
        blocks++;
        if (block->free) {
            free_blocks++;
            if (block->size > largest_free) largest_free = block->size;
        }
        if (block->size < sizeof(block_t)) break;
        block = block->next;
    }
    out->total_blocks = blocks;
    out->free_blocks = free_blocks;
    out->largest_free_block = largest_free;
}

uint32_t heap_check_integrity(void) {
    uint32_t errors = 0;
    uint32_t used_sum = 0;
    uint32_t allocated = 0;
    uint32_t allocated_requested = 0;
    uint64_t expected = HEAP_START;
    uint64_t heap_end = HEAP_START + HEAP_SIZE;
    block_t* block = heap_start;
    uint32_t limit = HEAP_SIZE / HEAP_MIN_BLOCK + 2;

    for (uint32_t i = 0; i < limit && block; i++) {
        if ((uint64_t)block != expected) {
            serial_puts("[heap] integrity error: non-contiguous block\n");
            errors++;
            break;
        }
        if (block->magic != HEAP_MAGIC) {
            serial_puts("[heap] integrity error: bad block magic\n");
            errors++;
            break;
        }
        if (block->size < sizeof(block_t) ||
            block->size > HEAP_SIZE ||
            (block->size & 7U) != 0 ||
            expected + block->size > heap_end) {
            serial_puts("[heap] integrity error: bad block size\n");
            errors++;
            break;
        }
        if (block->free) {
            if (block->requested != 0) {
                serial_puts("[heap] integrity error: free block accounting\n");
                errors++;
            }
        } else {
            used_sum += block->size;
            allocated++;
            allocated_requested += block->requested;
            if (block->requested == 0 ||
                block->requested > block->size - (uint32_t)sizeof(block_t) -
                                       HEAP_CANARY_BYTES) {
                serial_puts("[heap] integrity error: bad requested size\n");
                errors++;
            }
            if (HEAP_CANARY_BYTES > 0 &&
                *heap_canary_location(block) != HEAP_CANARY_WORD) {
                serial_puts("[heap] integrity error: canary mismatch\n");
                errors++;
            }
        }
        expected += block->size;
        block = block->next;
    }

    if (expected != heap_end) {
        serial_puts("[heap] integrity error: arena end mismatch\n");
        errors++;
    }
    if (used_sum != heap_used) {
        serial_puts("[heap] integrity error: used byte drift\n");
        errors++;
    }
    if (allocated != heap_live_blocks) {
        serial_puts("[heap] integrity error: live block drift\n");
        errors++;
    }
    if (allocated_requested != heap_live_bytes) {
        serial_puts("[heap] integrity error: live byte drift\n");
        errors++;
    }
    return errors;
}

#if MEMORY_TEST
int heap_test_corrupt_canary(void* ptr) {
    if (!ptr || HEAP_CANARY_BYTES == 0) return 0;
    uintptr_t address = (uintptr_t)ptr;
    if (address < HEAP_START + sizeof(block_t) ||
        address >= HEAP_START + HEAP_SIZE) return 0;
    block_t* block = (block_t*)((uint8_t*)ptr - sizeof(block_t));
    if (block->magic != HEAP_MAGIC || block->free) return 0;
    uint64_t* canary = heap_canary_location(block);
    *canary ^= 0x1ULL;
    return 1;
}
#endif
