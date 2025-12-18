#include <stdint.h>
#include <string.h>
#include "paging.h"

/* Page Frame Allocator */
#define PHYS_MEMORY_START   0x00100000   /* 1 MB */
#define PHYS_MEMORY_END     0x10000000   /* 256 MB (reasonable limit for emulation) */
#define PAGE_SIZE           4096
#define MAX_FRAMES          ((PHYS_MEMORY_END - PHYS_MEMORY_START) / PAGE_SIZE)

/* Bitmap for tracking allocated pages */
static uint8_t frame_bitmap[(MAX_FRAMES + 7) / 8];

/* Allocate a physical page frame */
uint32_t paging_alloc_frame(void) {
    /* Find first free bit */
    for (uint32_t i = 0; i < MAX_FRAMES; i++) {
        uint32_t byte_idx = i / 8;
        uint32_t bit_idx = i % 8;
        
        if (!(frame_bitmap[byte_idx] & (1 << bit_idx))) {
            /* Mark as allocated */
            frame_bitmap[byte_idx] |= (1 << bit_idx);
            return PHYS_MEMORY_START + (i * PAGE_SIZE);
        }
    }
    
    return 0; /* Out of memory */
}

/* Free a physical page frame */
void paging_free_frame(uint32_t addr) {
    if (addr < PHYS_MEMORY_START || addr >= PHYS_MEMORY_END) {
        return;
    }
    
    uint32_t i = (addr - PHYS_MEMORY_START) / PAGE_SIZE;
    uint32_t byte_idx = i / 8;
    uint32_t bit_idx = i % 8;
    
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
    uint32_t addr = paging_alloc_frame();
    if (addr == 0) {
        return 0; /* Out of memory */
    }
    
    /* Clear the page table */
    uint64_t* pt = (uint64_t*)(addr + 0xFFFF800000000000); /* Kernel virtual offset */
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
    return (uint64_t)paging_alloc_frame();
}

/* Free a specific physical frame for CoW */
void paging_free_frame_at(uint64_t paddr) {
    if (paddr == 0) return;
    paging_free_frame((uint32_t)paddr);
}
