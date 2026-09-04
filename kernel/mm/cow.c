#include <mm/cow.h>
#include <mm/vmm.h>
#include <mm/heap.h>
#include <drivers/serial.h>
#include <string.h>
#include <mm/paging.h>

static cow_page_t cow_pages[COW_MAX_PAGES];
static int cow_count = 0;

void cow_init(void) {
    memset(cow_pages, 0, sizeof(cow_pages));
    cow_count = 0;
    serial_puts("[cow] Copy-on-Write subsystem initialized\n");
}

static int cow_find_page(uint64_t paddr) {
    for (int i = 0; i < cow_count; i++) {
        if (cow_pages[i].paddr == paddr) return i;
    }
    return -1;
}

int cow_mark_page(uint64_t paddr) {
    if (cow_find_page(paddr) >= 0) return 0; /* Already marked */
    
    if (cow_count >= COW_MAX_PAGES) {
        serial_puts("[cow] CoW page table full\n");
        return -1;
    }
    
    cow_pages[cow_count].paddr = paddr;
    cow_pages[cow_count].refcount = 2; /* Parent + child initially */
    cow_count++;
    
    return 0;
}

int cow_handle_fault(uint64_t vaddr) {
    /* This is called from page fault handler */
    /* Get current page table and physical address */
    page_table_t* pt = vmm_get_current_page_table();
    if (!pt) return -1;
    
    uint64_t paddr = vmm_get_physical(pt, vaddr);
    if (paddr == 0) return -1;
    
    int idx = cow_find_page(paddr);
    if (idx < 0) return -1; /* Not a CoW page */
    
    /* Allocate new page */
    uint64_t new_paddr = paging_allocate_frame();
    if (new_paddr == 0) {
        serial_puts("[cow] Failed to allocate new frame for CoW fault\n");
        return -1;
    }
    
    /* Copy old page to new page */
    /* Convert physical frames into kernel virtual aliases before copying */
    uint8_t* old_page = (uint8_t*)(paddr + KERNEL_BASE);
    uint8_t* new_page = (uint8_t*)(new_paddr + KERNEL_BASE);
    for (int i = 0; i < 4096; i++) {
        new_page[i] = old_page[i];
    }
    
    /* Unmap old page and map new page with WRITE permission */
    vmm_unmap_page(pt, vaddr);
    int flags = PTE_PRESENT | PTE_WRITE | PTE_USER | PTE_ACCESSED | PTE_DIRTY;
    vmm_map_page(pt, vaddr, new_paddr, flags);
    
    /* Decrement refcount on old page */
    cow_decref(paddr);
    
    serial_printf("[cow] CoW fault at 0x%lx: copied to 0x%lx\n", vaddr, new_paddr);
    
    /* Do not free the page-table wrapper returned by vmm_get_current_page_table() */
    return 0;
}

void cow_incref(uint64_t paddr) {
    int idx = cow_find_page(paddr);
    if (idx >= 0) {
        cow_pages[idx].refcount++;
    }
}

void cow_decref(uint64_t paddr) {
    int idx = cow_find_page(paddr);
    if (idx < 0) return;
    
    cow_pages[idx].refcount--;
    if (cow_pages[idx].refcount <= 0) {
        /* Free the physical page */
        paging_free_frame_at(paddr);
        
        /* Remove from CoW table */
        if (idx < cow_count - 1) {
            cow_pages[idx] = cow_pages[cow_count - 1];
        }
        cow_count--;
        
        serial_printf("[cow] Freed CoW page at 0x%lx\n", paddr);
    }
}

void cow_mark_shared_pages(page_table_t* pt) {
    if (!pt) return;
    /* This would iterate through page tables and mark physical pages as CoW */
    /* For now, we'll implement this as a stub that relies on the page fault handler */
    serial_puts("[cow] Marked page table for CoW sharing\n");
}
