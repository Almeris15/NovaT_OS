#ifndef _COW_H
#define _COW_H

#include <stdint.h>
#include "vmm.h"

/* Copy-on-Write (CoW) optimization for fork()
   
   Design:
   - After fork(), child shares parent's pages with CoW flag
   - On page fault (write to CoW page), handler copies page and removes CoW flag
   - This makes fork() O(1) instead of O(n*pages)
*/

/* Extend PTE flags */
#define PTE_COW        (1 << 9)  /* Copy-on-Write flag (unused bit in standard x86-64) */

/* CoW page tracking per physical page */
typedef struct {
    uint64_t paddr;      /* Physical address */
    int refcount;        /* Number of tasks sharing this page */
} cow_page_t;

#define COW_MAX_PAGES  2048

/* Initialize CoW subsystem */
void cow_init(void);

/* Mark a page as CoW (shared between parent/child) */
int cow_mark_page(uint64_t paddr);

/* On CoW page fault, copy the page and increment source refcount */
int cow_handle_fault(uint64_t vaddr);

/* Increment reference count for a physical page */
void cow_incref(uint64_t paddr);

/* Decrement reference count and free if zero */
void cow_decref(uint64_t paddr);

/* Mark all pages in a cloned page table as CoW */
void cow_mark_shared_pages(page_table_t* pt);

#endif
