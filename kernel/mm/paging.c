#include <stdint.h>
#include <string.h>
#include <mm/paging.h>

/* Page Frame Allocator uses the PHYS_MEMORY_START/END provided in paging.h */
#define PAGE_SIZE           4096
#define MAX_FRAMES          ((PHYS_MEMORY_END - PHYS_MEMORY_START) / PAGE_SIZE)

/* Bitmap for tracking allocated pages */
static uint8_t frame_bitmap[(MAX_FRAMES + 7) / 8];

/* Local helper to print 64-bit hex using serial (avoid external dependency) */
static void paging_puthex64(uint64_t v) {
    extern void serial_puts(const char*);
    char buf[19];
    const char *hex = "0123456789ABCDEF";
    buf[0] = '0'; buf[1] = 'x';
    for (int i = 0; i < 16; ++i) {
        buf[17 - i] = hex[v & 0xF];
        v >>= 4;
    }
    buf[18] = '\0';
    serial_puts(buf);
}

/* Allocate a physical page frame */
uint64_t paging_alloc_frame(void) {
    /* Find first free bit */
    for (uint32_t i = 0; i < MAX_FRAMES; i++) {
        uint32_t byte_idx = i / 8;
        uint32_t bit_idx = i % 8;
        
        if (!(frame_bitmap[byte_idx] & (1 << bit_idx))) {
            /* Mark as allocated */
            frame_bitmap[byte_idx] |= (1 << bit_idx);
            return (uint64_t)PHYS_MEMORY_START + (uint64_t)(i * PAGE_SIZE);
        }
    }
    
    return 0; /* Out of memory */
}

/* Free a physical page frame */
void paging_free_frame(uint64_t addr) {
    if (addr < PHYS_MEMORY_START || addr >= PHYS_MEMORY_END) {
        return;
    }

    uint64_t i = (addr - PHYS_MEMORY_START) / PAGE_SIZE;
    uint64_t byte_idx = i / 8;
    uint64_t bit_idx = i % 8;

    frame_bitmap[byte_idx] &= ~(1 << bit_idx);
}

/* Map a virtual address to physical address in a page table */
void paging_map_page(uint64_t* page_table, uint64_t vaddr, uint64_t paddr, uint64_t flags) {
    /* Page table index = bits 12-20 of virtual address */
    uint32_t pt_idx = (vaddr >> 12) & 0x1FF;
    
    /* Set page table entry */
    page_table[pt_idx] = (paddr & 0xFFFFF000) | flags | PAGE_PRESENT;
}

/* Create a new page table */
uint64_t* paging_create_page_table(void) {
    uint64_t addr = paging_alloc_frame();
    if (addr == 0) {
        return 0; /* Out of memory */
    }
    
    /* Clear the page table */
    uint64_t* pt = (uint64_t*)(addr + KERNEL_BASE); /* Kernel virtual offset */
    memset(pt, 0, PAGE_SIZE);
    
    return pt;
}

/* Initialize memory tracking (mark kernel space as used) */
void paging_init_allocator(void) {
    /* Mark first 4 frames as used (bootloader + kernel start) */
    for (uint32_t i = 0; i < 4; i++) {
        uint32_t byte_idx = i / 8;
        uint32_t bit_idx = i % 8;
        frame_bitmap[byte_idx] |= (1 << bit_idx);
    }
    /* Diagnostic: print configured physical bounds at init */
    extern void serial_puts(const char*);
    serial_puts("[paging] init_allocator done; PHYS_MEMORY_START=");
    paging_puthex64(PHYS_MEMORY_START);
    serial_puts(" PHYS_MEMORY_END=");
    paging_puthex64(PHYS_MEMORY_END);
    serial_puts("\n");
}

/* Get number of free frames */
uint32_t paging_free_frames(void) {
    uint32_t free = 0;
    for (uint32_t i = 0; i < MAX_FRAMES; i++) {
        uint32_t byte_idx = i / 8;
        uint32_t bit_idx = i % 8;
        
        if (!(frame_bitmap[byte_idx] & (1 << bit_idx))) {
            free++;
        }
    }
    return free;
}

/* Allocate a physical frame for CoW - returns physical address */
uint64_t paging_allocate_frame(void) {
    return paging_alloc_frame();
}

/* Free a specific physical frame for CoW */
void paging_free_frame_at(uint64_t paddr) {
    if (paddr == 0) return;
    paging_free_frame(paddr);
}
