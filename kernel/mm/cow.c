#include <mm/cow.h>
#include <mm/vmm.h>
#include <mm/heap.h>
#include <drivers/serial.h>
#include <lib/string.h>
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
    int existing = cow_find_page(paddr);
    if (existing >= 0) {
        cow_pages[existing].refcount++;
        return 0;
    }
    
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
    
    uint64_t page_vaddr = vaddr & ~0xFFFULL;
    uint64_t paddr = vmm_get_physical(pt, page_vaddr) & ~0xFFFULL;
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
    
    uint64_t flags = PTE_PRESENT | PTE_WRITE | PTE_USER | PTE_ACCESSED | PTE_DIRTY | PAGE_NX;
    if (vmm_map_page(pt, page_vaddr, new_paddr, flags) != 0) {
        if (paging_free_frame(new_paddr) != 0) {
            serial_puts("[cow] Failed to release frame after CoW map failure\n");
        }
        return -1;
    }
    
    /* Decrement refcount on old page */
    if (cow_decref(paddr) != 0) {
        serial_puts("[cow] Failed to decrement old frame reference after CoW fault\n");
        return -1;
    }
    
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

int cow_decref(uint64_t paddr) {
    int idx = cow_find_page(paddr);
    if (idx < 0) return -1;
    
    cow_pages[idx].refcount--;
    if (cow_pages[idx].refcount <= 0) {
        /* Free the physical page */
        if (paging_free_frame_at(paddr) != 0) {
            cow_pages[idx].refcount = 1;
            serial_puts("[cow] Failed to release shared frame\n");
            return -1;
        }
        
        /* Remove from CoW table */
        if (idx < cow_count - 1) {
            cow_pages[idx] = cow_pages[cow_count - 1];
        }
        cow_count--;
        
        serial_printf("[cow] Freed CoW page at 0x%lx\n", paddr);
    }
    return 0;
}

void cow_mark_shared_pages(page_table_t* pt) {
    if (!pt) return;

    /* Walk the child's page table and register all shared physical pages
     * in the CoW table so cow_handle_fault() can find them on write faults. */
    for (int pml4_idx = 0; pml4_idx < 256; pml4_idx++) {
        uint64_t pml4e = pt->pml4[pml4_idx];
        if (!(pml4e & PTE_PRESENT)) continue;

        uint64_t* pdpt = (uint64_t*)((pml4e & ~0xFFF) + KERNEL_BASE);
        for (int pdpt_idx = 0; pdpt_idx < 512; pdpt_idx++) {
            uint64_t pdpte = pdpt[pdpt_idx];
            if (!(pdpte & PTE_PRESENT) || (pdpte & PTE_PS)) continue;

            uint64_t* pd = (uint64_t*)((pdpte & ~0xFFF) + KERNEL_BASE);
            for (int pd_idx = 0; pd_idx < 512; pd_idx++) {
                uint64_t pde = pd[pd_idx];
                if (!(pde & PTE_PRESENT) || (pde & PTE_PS)) continue;

                uint64_t* pt_table = (uint64_t*)((pde & ~0xFFF) + KERNEL_BASE);
                for (int pt_idx = 0; pt_idx < 512; pt_idx++) {
                    uint64_t pte = pt_table[pt_idx];
                    if ((pte & PTE_PRESENT) &&
                        (pte & (PTE_COW | PTE_SHARED))) {
                        uint64_t paddr = pte & 0x000FFFFFFFFFF000ULL;
                        if (cow_mark_page(paddr) != 0) {
                            serial_puts("[cow] Failed to track shared frame\n");
                        }
                    }
                }
            }
        }
    }
    serial_puts("[cow] Marked shared pages for CoW tracking\n");
}
