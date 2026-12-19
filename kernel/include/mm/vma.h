#ifndef _MM_VMA_H
#define _MM_VMA_H

#include <stdint.h>

/* Per-task virtual memory area table.
 *
 * The table tracks every mmap() region (anonymous, file-backed shared, and
 * file-backed private) for grow-down faults, partial munmap splitting, and
 * adjacent-region coalescing. Ranges are page aligned and half-open [start,end).
 * It is embedded in task_t so fork/exec/teardown never need a heap allocation.
 */
#define VMA_MAX_REGIONS 32

typedef struct {
    uint64_t start;
    uint64_t end;
    uint64_t file_offset; /* backing offset corresponding to start */
    int prot;             /* PROT_* */
    int flags;            /* normalized MAP_* bits */
    int used;
} vma_t;

typedef struct {
    vma_t regions[VMA_MAX_REGIONS];
} vma_table_t;

void vma_table_init(vma_table_t* table);
void vma_table_copy(vma_table_t* dst, const vma_table_t* src);
int vma_count(const vma_table_t* table);

/* Add a region. Adjacent regions with identical protection/flags and
 * contiguous backing offsets are coalesced. Fails if a region overlaps an
 * existing entry or the table is full. */
int vma_add(vma_table_t* table, uint64_t start, uint64_t end, int prot,
            int flags, uint64_t file_offset);

vma_t* vma_find(vma_table_t* table, uint64_t addr);
int vma_range_overlaps(const vma_table_t* table, uint64_t start, uint64_t end);

/* Mailbox for finding a grow-down candidate below page_addr. */
vma_t* vma_find_growdown(vma_table_t* table, uint64_t page_addr);
/* Expand a grow-down region to include page_addr. Rejects collisions with
 * other regions and addresses below the 64 KiB minimum. */
int vma_expand_down(vma_table_t* table, vma_t* region, uint64_t page_addr);

/* Split/trim/remove regions intersecting [start,end). */
int vma_remove_range(vma_table_t* table, uint64_t start, uint64_t end);
/* Split at range boundaries and change prot for fully covered subregions. */
int vma_protect_range(vma_table_t* table, uint64_t start, uint64_t end,
                      int prot);

#endif /* _MM_VMA_H */
