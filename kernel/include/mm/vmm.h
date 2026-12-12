#ifndef _VMM_H
#define _VMM_H

#include <stdint.h>
#include "task.h"
#include "paging.h"

/* Page table entry flags */
#define PTE_PRESENT    (1 << 0)
#define PTE_WRITE      (1 << 1)
#define PTE_USER       (1 << 2)
#define PTE_ACCESSED   (1 << 5)
#define PTE_DIRTY      (1 << 6)
#define PTE_PS         (1ULL << 7)   /* Page Size: PD entry is a 2MB huge page */
#define PTE_COW        (1ULL << 9)   /* Software-managed copy-on-write page */
#define PTE_OWNED      (1ULL << 10)  /* Leaf frame is owned by this address space */
#define PTE_SHARED     (1ULL << 11)  /* Read-only leaf frame has shared references */
/* Software-only leaf marker for a file-backed MAP_SHARED page. Must live above
 * the physical-address field (bits 12-51) and outside PAGE_NX; bit 52 is one of
 * the available bits the CPU ignores, which requires CR4.PKE to stay clear
 * (the kernel never enables protection keys). */
#define PTE_FILE       (1ULL << 52)
#define PTE_NOCACHE    (1ULL << 4)   /* PCD: bypass caches for MMIO ranges */

#define USER_STACK_TOP    0x00007FFFFFFFFFFF
#define USER_STACK_SIZE   (2 * 1024 * 1024)  /* 2MB */
/* KERNEL_BASE is defined in paging.h to keep a single authoritative value */

/* Centralized runtime-controlled VMM debug block. Uses the debug subsystem
 * so debug verbosity can be configured at runtime rather than compile-time.
 */
#include "debug.h"

#define VMM_DEBUG_BLOCK(x) do { if (debug_get_level() <= LOG_DEBUG) { x; } } while(0)

/* Page table structure (64-bit) */
typedef struct {
    uint64_t* pml4;
} page_table_t;

/* Initialize virtual memory manager */
void vmm_init(void);

/* Create new page table for a task */
page_table_t* vmm_create_page_table(void);

/* Destroy page table */
void vmm_destroy_page_table(page_table_t* pt);

/* Map a virtual address to physical address. The frame is registered as owned
 * by this address space unless it is shared by another mapping. */
int vmm_map_page(page_table_t* pt, uint64_t vaddr, uint64_t paddr, uint64_t flags);

/* Map a frame that is shared by more than one mapping (file-backed MAP_SHARED).
 * The PTE is installed without the owned bit, so unmapping or tearing down one
 * address space never releases a frame another mapping still references. */
int vmm_map_shared_page(page_table_t* pt, uint64_t vaddr, uint64_t paddr,
                        uint64_t flags);

/* Split a 2MB huge page at vaddr into 512 4KB pages in the given page table.
 * Needed because the bootloader may map low addresses as huge pages without
 * PTE_USER, blocking user-mode access. */
int vmm_split_huge_page(page_table_t* pt, uint64_t vaddr);

/* Unmap a virtual address */
void vmm_unmap_page(page_table_t* pt, uint64_t vaddr);

/* Get physical address from virtual address */
uint64_t vmm_get_physical(page_table_t* pt, uint64_t vaddr);

/* Check that a virtual address resolves through user-accessible page entries. */
int vmm_is_user_accessible(page_table_t* pt, uint64_t vaddr);

/* Ensure every page in a current user range is writable, resolving CoW pages. */
int vmm_prepare_user_write(page_table_t* pt, uint64_t addr, uint64_t len);

/* Change user page permissions without replacing its frame or CoW metadata. */
int vmm_protect_user_page(page_table_t* pt, uint64_t vaddr, uint64_t flags);

/* Switch to a page table (load CR3) */
void vmm_switch_page_table(page_table_t* pt);

/* Get a static wrapper for current CR3; callers must not free the returned pointer. */
page_table_t* vmm_get_current_page_table(void);

/* Kernel page table used when no user address space is active. */
page_table_t* vmm_kernel_page_table(void);

/* Page fault handler */
void vmm_page_fault_handler(uint64_t error_code, uint64_t faulting_addr);

/* Clone page table (for fork) */
page_table_t* vmm_clone_page_table(page_table_t* src);

/* Set up user stack for a task (demand-paged) */
int vmm_setup_user_stack(page_table_t* pt, uint64_t* stack_top_out);

#endif
