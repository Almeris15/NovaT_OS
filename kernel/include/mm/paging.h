#ifndef PAGING_H
#define PAGING_H

#include <stdint.h>
#include <boot/boot_contract.h>

#ifndef KERNEL_BASE
#define KERNEL_BASE 0xFFFF800000000000ULL
#endif

/* Expose physical memory bounds used by the early boot allocator so
 * runtime checks in the VMM can validate page-table physical frames.
 */
#ifndef PHYS_MEMORY_START
#define PHYS_MEMORY_START 0x00100000ULL
#endif
#ifndef PHYS_MEMORY_END
#define PHYS_MEMORY_END   0x100000000ULL
#endif

/* Page Table Entry Flags */
#define PAGE_PRESENT        0x001
#define PAGE_WRITE          0x002
#define PAGE_USER           0x004
#define PAGE_WRITETHROUGH   0x008
#define PAGE_NOCACHE        0x010
#define PAGE_ACCESSED       0x020
#define PAGE_DIRTY          0x040
#define PAGE_HUGE           0x080
#define PAGE_GLOBAL         0x100
#define PAGE_NX             0x8000000000000000

/* Paging API */
uint64_t paging_alloc_frame(void);
int paging_free_frame(uint64_t addr);
void paging_map_page(uint64_t* page_table, uint64_t vaddr, uint64_t paddr, uint64_t flags);
uint64_t* paging_create_page_table(void);
int paging_init_allocator(const boot_params_t* boot_params);
uint32_t paging_free_frames(void);

/* CoW support */
uint64_t paging_allocate_frame(void);  /* Allocate a physical frame, return physical address */
int paging_free_frame_at(uint64_t paddr);  /* Free a specific physical frame */

#if MEMORY_TEST
/* Test-only deterministic frame allocation failure injection. */
void paging_test_fail_after(int allocations);
void paging_test_clear_failure(void);
#endif

#endif
