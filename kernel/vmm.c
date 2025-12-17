#include "vmm.h"
#include "paging.h"
#include "heap.h"
#include "panic.h"
#include "serial.h"
#include "task.h"
#include <string.h>

static page_table_t* kernel_page_table = NULL;

void vmm_init(void) {
    /* Get current page table (set up by bootloader) */
    uint64_t cr3;
    __asm__ __volatile__("mov %%cr3, %0" : "=r"(cr3));
    
    kernel_page_table = (page_table_t*)malloc(sizeof(page_table_t));
    ASSERT(kernel_page_table != NULL);
    kernel_page_table->pml4 = (uint64_t*)cr3;
    
    /* Enable NX (No-Execute) if supported: set EFER.NXE */
    const uint32_t MSR_EFER = 0xC0000080;
    const uint64_t EFER_NXE = (1ULL << 11);
    uint64_t efer_low, efer_high;
    uint64_t efer;
    __asm__ __volatile__("rdmsr" : "=a"(efer_low), "=d"(efer_high) : "c"(MSR_EFER));
    efer = (efer_high << 32) | efer_low;
    if ((efer & EFER_NXE) == 0) {
        efer |= EFER_NXE;
        __asm__ __volatile__("wrmsr" : : "c"(MSR_EFER), "a"((uint32_t)efer), "d"((uint32_t)(efer >> 32)));
        serial_puts("[vmm] Enabled EFER.NXE for DEP\n");
    }
    
    serial_puts("[vmm] Initialized virtual memory manager\n");
}

page_table_t* vmm_create_page_table(void) {
    page_table_t* pt = (page_table_t*)malloc(sizeof(page_table_t));
    if (!pt) return NULL;
    
    /* Allocate PML4 */
    uint64_t pml4_frame = paging_alloc_frame();
    if (!pml4_frame) {
        free(pt);
        return NULL;
    }
    
    pt->pml4 = (uint64_t*)pml4_frame;
    memset((void*)pt->pml4, 0, 4096);
    
    /* Copy kernel mappings (upper half) from kernel page table */
    if (kernel_page_table) {
        for (int i = 256; i < 512; i++) {
            pt->pml4[i] = kernel_page_table->pml4[i];
        }
    }
    
    return pt;
}

void vmm_destroy_page_table(page_table_t* pt) {
    if (!pt) return;
    
    /* Free user-space page tables (lower half only) */
    for (int pml4_idx = 0; pml4_idx < 256; pml4_idx++) {
        if (!(pt->pml4[pml4_idx] & PTE_PRESENT)) continue;
        
        uint64_t* pdpt = (uint64_t*)(pt->pml4[pml4_idx] & ~0xFFF);
        for (int pdpt_idx = 0; pdpt_idx < 512; pdpt_idx++) {
            if (!(pdpt[pdpt_idx] & PTE_PRESENT)) continue;
            
            uint64_t* pd = (uint64_t*)(pdpt[pdpt_idx] & ~0xFFF);
            for (int pd_idx = 0; pd_idx < 512; pd_idx++) {
                if (!(pd[pd_idx] & PTE_PRESENT)) continue;
                
                uint64_t* pt_table = (uint64_t*)(pd[pd_idx] & ~0xFFF);
                paging_free_frame((uint64_t)pt_table);
            }
            paging_free_frame((uint64_t)pd);
        }
        paging_free_frame((uint64_t)pdpt);
    }
    
    paging_free_frame((uint64_t)pt->pml4);
    free(pt);
}

int vmm_map_page(page_table_t* pt, uint64_t vaddr, uint64_t paddr, uint64_t flags) {
    if (!pt) return -1;
    
    /* Extract indices */
    uint64_t pml4_idx = (vaddr >> 39) & 0x1FF;
    uint64_t pdpt_idx = (vaddr >> 30) & 0x1FF;
    uint64_t pd_idx   = (vaddr >> 21) & 0x1FF;
    uint64_t pt_idx   = (vaddr >> 12) & 0x1FF;
    
    /* Get or create PDPT */
    uint64_t* pdpt;
    if (!(pt->pml4[pml4_idx] & PTE_PRESENT)) {
        uint64_t frame = paging_alloc_frame();
        if (!frame) return -1;
        memset((void*)frame, 0, 4096);
        pt->pml4[pml4_idx] = frame | PTE_PRESENT | PTE_WRITE | (flags & PTE_USER);
    }
    pdpt = (uint64_t*)(pt->pml4[pml4_idx] & ~0xFFF);
    
    /* Get or create PD */
    uint64_t* pd;
    if (!(pdpt[pdpt_idx] & PTE_PRESENT)) {
        uint64_t frame = paging_alloc_frame();
        if (!frame) return -1;
        memset((void*)frame, 0, 4096);
        pdpt[pdpt_idx] = frame | PTE_PRESENT | PTE_WRITE | (flags & PTE_USER);
    }
    pd = (uint64_t*)(pdpt[pdpt_idx] & ~0xFFF);
    
    /* Get or create PT */
    uint64_t* pt_table;
    if (!(pd[pd_idx] & PTE_PRESENT)) {
        uint64_t frame = paging_alloc_frame();
        if (!frame) return -1;
        memset((void*)frame, 0, 4096);
        pd[pd_idx] = frame | PTE_PRESENT | PTE_WRITE | (flags & PTE_USER);
    }
    pt_table = (uint64_t*)(pd[pd_idx] & ~0xFFF);
    
    /* Map page */
    pt_table[pt_idx] = (paddr & ~0xFFF) | flags;
    
    /* Flush TLB for this address */
    __asm__ __volatile__("invlpg (%0)" : : "r"(vaddr) : "memory");
    
    return 0;
}

void vmm_unmap_page(page_table_t* pt, uint64_t vaddr) {
    if (!pt) return;
    
    uint64_t pml4_idx = (vaddr >> 39) & 0x1FF;
    uint64_t pdpt_idx = (vaddr >> 30) & 0x1FF;
    uint64_t pd_idx   = (vaddr >> 21) & 0x1FF;
    uint64_t pt_idx   = (vaddr >> 12) & 0x1FF;
    
    if (!(pt->pml4[pml4_idx] & PTE_PRESENT)) return;
    uint64_t* pdpt = (uint64_t*)(pt->pml4[pml4_idx] & ~0xFFF);
    
    if (!(pdpt[pdpt_idx] & PTE_PRESENT)) return;
    uint64_t* pd = (uint64_t*)(pdpt[pdpt_idx] & ~0xFFF);
    
    if (!(pd[pd_idx] & PTE_PRESENT)) return;
    uint64_t* pt_table = (uint64_t*)(pd[pd_idx] & ~0xFFF);
    
    pt_table[pt_idx] = 0;
    __asm__ __volatile__("invlpg (%0)" : : "r"(vaddr) : "memory");
}

uint64_t vmm_get_physical(page_table_t* pt, uint64_t vaddr) {
    if (!pt) return 0;
    
    uint64_t pml4_idx = (vaddr >> 39) & 0x1FF;
    uint64_t pdpt_idx = (vaddr >> 30) & 0x1FF;
    uint64_t pd_idx   = (vaddr >> 21) & 0x1FF;
    uint64_t pt_idx   = (vaddr >> 12) & 0x1FF;
    
    if (!(pt->pml4[pml4_idx] & PTE_PRESENT)) return 0;
    uint64_t* pdpt = (uint64_t*)(pt->pml4[pml4_idx] & ~0xFFF);
    
    if (!(pdpt[pdpt_idx] & PTE_PRESENT)) return 0;
    uint64_t* pd = (uint64_t*)(pdpt[pdpt_idx] & ~0xFFF);
    
    if (!(pd[pd_idx] & PTE_PRESENT)) return 0;
    uint64_t* pt_table = (uint64_t*)(pd[pd_idx] & ~0xFFF);
    
    if (!(pt_table[pt_idx] & PTE_PRESENT)) return 0;
    
    return (pt_table[pt_idx] & ~0xFFF) | (vaddr & 0xFFF);
}

void vmm_switch_page_table(page_table_t* pt) {
    if (!pt) return;
    __asm__ __volatile__("mov %0, %%cr3" : : "r"((uint64_t)pt->pml4) : "memory");
}

page_table_t* vmm_get_current_page_table(void) {
    uint64_t cr3;
    __asm__ __volatile__("mov %%cr3, %0" : "=r"(cr3));
    
    page_table_t* pt = (page_table_t*)malloc(sizeof(page_table_t));
    if (pt) {
        pt->pml4 = (uint64_t*)cr3;
    }
    return pt;
}

void vmm_page_fault_handler(uint64_t error_code, uint64_t faulting_addr) {
    /* Get current page table */
    uint64_t cr3;
    __asm__ __volatile__("mov %%cr3, %0" : "=r"(cr3));
    page_table_t pt_wrapper;
    pt_wrapper.pml4 = (uint64_t*)cr3;
    
    /* Check if page not present */
    if (!(error_code & 0x1)) {
        /* Check if address is in valid user range */
        if (faulting_addr < 0x0000800000000000ULL) {  /* User space */
            /* Align to page boundary */
            uint64_t page_addr = faulting_addr & ~0xFFF;
            
            /* Allocate physical frame */
            uint64_t paddr = paging_alloc_frame();
            if (!paddr) {
                serial_printf("[vmm] Out of memory for page at 0x%x\n", page_addr);
                PANIC("Out of physical memory");
            }
            
            /* Determine flags based on access; default NX for demand-paged (stack/heap) */
            uint64_t flags = PTE_PRESENT | PTE_USER | PAGE_NX;
            if (error_code & 0x2) {  /* Write access */
                flags |= PTE_WRITE;
            }
            
            /* Stack guard page detection: do not grow into guard */
            task_t* t = task_current();
            if (t && t->ring == 3 && t->user_stack_base) {
                uint64_t guard_lo = t->user_stack_base;
                uint64_t guard_hi = guard_lo + 4096; /* one page guard */
                if (page_addr >= guard_lo && page_addr < guard_hi) {
                    serial_printf("[vmm] Stack overflow into guard page at 0x%x\n", page_addr);
                    PANIC("Stack overflow");
                }
            }

            /* Map the page */
            if (vmm_map_page(&pt_wrapper, page_addr, paddr, flags) != 0) {
                paging_free_frame(paddr);
                serial_printf("[vmm] Failed to map page at 0x%x\n", page_addr);
                PANIC("Failed to map page");
            }
            
            /* Zero the page */
            memset((void*)page_addr, 0, 4096);
            
            serial_printf("[vmm] Demand-paged: 0x%x -> 0x%x (flags=0x%x)\n", 
                         page_addr, paddr, flags);
            return;  /* Success - return to user code */
        }
    }
    
    /* Invalid page fault - log details and panic */
    serial_printf("[vmm] FATAL Page fault at 0x%x (error code: 0x%x)\n", 
                 faulting_addr, error_code);
    
    if (!(error_code & 0x1)) {
        serial_puts("[vmm] Page not present\n");
    }
    if (error_code & 0x2) {
        serial_puts("[vmm] Write access\n");
    }
    if (error_code & 0x4) {
        serial_puts("[vmm] User mode access\n");
    }
    if (error_code & 0x8) {
        serial_puts("[vmm] Reserved bit violation\n");
    }
    
    PANIC("Invalid page fault");
}

page_table_t* vmm_clone_page_table(page_table_t* src) {
    if (!src) return NULL;
    
    page_table_t* dst = vmm_create_page_table();
    if (!dst) return NULL;
    
    /* Copy user-space mappings (lower half) */
    for (int i = 0; i < 256; i++) {
        dst->pml4[i] = src->pml4[i];
    }
    
    return dst;
}

int vmm_setup_user_stack(page_table_t* pt, uint64_t* stack_top_out) {
    if (!pt || !stack_top_out) return -1;
    
    /* User stack: top at USER_STACK_TOP, size USER_STACK_SIZE */
    /* Note: Stack grows down, so we don't allocate pages yet */
    /* Pages will be allocated on-demand via page faults */
    
    *stack_top_out = USER_STACK_TOP;
    serial_printf("[vmm] User stack region: 0x%x (demand-paged)\n", USER_STACK_TOP);
    
    return 0;
}
