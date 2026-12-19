#include <stdint.h>
#include <stdint.h>
#include <lib/string.h>
#include <mm/paging.h>
#include "serial.h"

#define PAGE_SIZE           4096
#define MAX_FRAMES          ((PHYS_MEMORY_END - PHYS_MEMORY_START) / PAGE_SIZE)

#define PAGE_SIZE           4096
#define MAX_FRAMES          ((PHYS_MEMORY_END - PHYS_MEMORY_START) / PAGE_SIZE)

/* Bitmap for tracking allocated pages */
static uint8_t frame_bitmap[(MAX_FRAMES + 7) / 8];
static uint8_t reserved_bitmap[(MAX_FRAMES + 7) / 8];

extern uint8_t __kernel_start[];
extern uint8_t __kernel_file_end[];
extern uint8_t __kernel_end[];
extern uint8_t _start[];

static void set_frame_range(uint64_t start, uint64_t end, int allocated) {
    if (start < PHYS_MEMORY_START) start = PHYS_MEMORY_START;
    if (end > PHYS_MEMORY_END) end = PHYS_MEMORY_END;
    if (start >= end) return;

    start = (start + PAGE_SIZE - 1) & ~((uint64_t)PAGE_SIZE - 1);
    end &= ~((uint64_t)PAGE_SIZE - 1);
    for (uint64_t address = start; address < end; address += PAGE_SIZE) {
        uint32_t frame = (uint32_t)((address - PHYS_MEMORY_START) / PAGE_SIZE);
        uint8_t mask = (uint8_t)(1U << (frame & 7));
        if (allocated) frame_bitmap[frame / 8] |= mask;
        else frame_bitmap[frame / 8] &= (uint8_t)~mask;
    }
}

static void set_reserved_range(uint64_t start, uint64_t end, int reserved) {
    if (start < PHYS_MEMORY_START) start = PHYS_MEMORY_START;
    if (end > PHYS_MEMORY_END) end = PHYS_MEMORY_END;
    if (start >= end) return;

    start = (start + PAGE_SIZE - 1) & ~((uint64_t)PAGE_SIZE - 1);
    end &= ~((uint64_t)PAGE_SIZE - 1);
    for (uint64_t address = start; address < end; address += PAGE_SIZE) {
        uint32_t frame = (uint32_t)((address - PHYS_MEMORY_START) / PAGE_SIZE);
        uint8_t mask = (uint8_t)(1U << (frame & 7));
        if (reserved) reserved_bitmap[frame / 8] |= mask;
        else reserved_bitmap[frame / 8] &= (uint8_t)~mask;
    }
}

static void reserve_frame_range(uint64_t start, uint64_t end) {
    if (start < PHYS_MEMORY_START) start = PHYS_MEMORY_START;
    if (end > PHYS_MEMORY_END) end = PHYS_MEMORY_END;
    if (start >= end) return;

    start &= ~((uint64_t)PAGE_SIZE - 1);
    if (end > UINT64_MAX - (PAGE_SIZE - 1)) {
        end = PHYS_MEMORY_END;
    } else {
        end = (end + PAGE_SIZE - 1) & ~((uint64_t)PAGE_SIZE - 1);
    }
    set_frame_range(start, end, 1);
    set_reserved_range(start, end, 1);
}

/* Minimum usable RAM the allocator needs: QEMU profiles below 32 MiB do not
 * leave enough room for the kernel heap, page tables, and scheduler stacks. */
#define BOOT_MIN_USABLE_MEMORY (24ULL * 1024ULL * 1024ULL)

static int validate_framebuffer(const boot_fb_info_t* fb) {
    if (fb->available > 1U) return 0;
    if (!fb->available) {
        return fb->base == 0 && fb->width == 0 && fb->height == 0 &&
               fb->pitch == 0 && fb->bpp == 0;
    }
    if (fb->base == 0 || fb->width == 0 || fb->height == 0 ||
        fb->width > BOOT_FB_MAX_DIMENSION ||
        fb->height > BOOT_FB_MAX_DIMENSION) {
        return 0;
    }
    if (fb->bpp != 15U && fb->bpp != 16U && fb->bpp != 24U && fb->bpp != 32U) {
        return 0;
    }
    uint64_t min_pitch = ((uint64_t)fb->width * fb->bpp + 7U) / 8U;
    if ((uint64_t)fb->pitch < min_pitch) return 0;
    uint64_t fb_size = (uint64_t)fb->pitch * fb->height;
    if (fb_size == 0 || fb->base >= PHYS_MEMORY_END ||
        fb->base > PHYS_MEMORY_END - fb_size) {
        return 0;
    }
    return 1;
}

static int validate_signature(const boot_params_t* boot_params) {
    const boot_signature_info_t* sig = &boot_params->signature;
    if (sig->present > 1U || sig->algorithm > BOOT_SIG_ALG_MAX) return 0;
    if (!sig->present) {
        return sig->algorithm == BOOT_SIG_ALG_NONE && sig->signature == 0 &&
               sig->signature_size == 0 && sig->image_base == 0 &&
               sig->image_size == 0;
    }
    if (sig->algorithm == BOOT_SIG_ALG_NONE || sig->signature_size == 0 ||
        sig->signature_size > BOOT_SIG_MAX_SIZE || sig->signature == 0 ||
        sig->signature >= PHYS_MEMORY_END ||
        sig->signature > PHYS_MEMORY_END - sig->signature_size) {
        return 0;
    }
    return sig->image_base == boot_params->kernel_phys_start &&
           sig->image_size == boot_params->kernel_image_size;
}

static int validate_event_log(const boot_params_t* boot_params) {
    if (boot_params->tcg2_event_log_format > BOOT_EVENTLOG_FORMAT_MAX) return 0;
    if (boot_params->tcg2_event_log_format == BOOT_EVENTLOG_FORMAT_NONE) {
        return boot_params->tcg2_event_log == 0 &&
               boot_params->tcg2_event_log_size == 0;
    }
    return boot_params->tcg2_event_log != 0 &&
           boot_params->tcg2_event_log_size != 0 &&
           boot_params->tcg2_event_log < PHYS_MEMORY_END &&
           boot_params->tcg2_event_log_size <=
               PHYS_MEMORY_END - boot_params->tcg2_event_log;
}

static int validate_boot_params(const boot_params_t* boot_params,
                                const boot_memory_region_t** regions_out) {
    uintptr_t params_address = (uintptr_t)boot_params;
    if (!boot_params ||
        params_address < 0x1000U ||
        params_address > 0x100000000ULL - sizeof(*boot_params) ||
        boot_params->magic != BOOT_PARAMS_MAGIC ||
        boot_params->version != BOOT_PARAMS_VERSION ||
        boot_params->size != sizeof(*boot_params) ||
        boot_params->boot_source > BOOT_SOURCE_UEFI ||
        boot_params->memory_map_count == 0 ||
        boot_params->memory_map_count > BOOT_MEMORY_MAP_MAX_ENTRIES ||
        boot_params->memory_map_entry_size != sizeof(boot_memory_region_t) ||
        boot_params->memory_map > 0x100000000ULL ||
        boot_params->memory_map_count >
            (0x100000000ULL - boot_params->memory_map) /
                sizeof(boot_memory_region_t) ||
        (boot_params->memory_map & 7U) != 0 ||
        (boot_params->boot_source == BOOT_SOURCE_BIOS &&
         (params_address != BOOT_PARAMS_PHYS_ADDR ||
          boot_params->memory_map != BOOT_E820_MAP_PHYS_ADDR)) ||
        (boot_params->boot_source == BOOT_SOURCE_UEFI &&
         boot_params->boot_drive != UINT32_MAX)) {
        return 0;
    }
    if (!validate_framebuffer(&boot_params->fb) ||
        !validate_signature(boot_params) ||
        !validate_event_log(boot_params)) {
        return 0;
    }

    uint64_t kernel_start = (uint64_t)(uintptr_t)__kernel_start;
    uint64_t kernel_file_end = (uint64_t)(uintptr_t)__kernel_file_end;
    uint64_t kernel_end = (uint64_t)(uintptr_t)__kernel_end;
    if (boot_params->kernel_phys_start != kernel_start ||
        boot_params->kernel_image_size != kernel_file_end - kernel_start ||
        boot_params->kernel_memory_end != kernel_end ||
    boot_params->kernel_entry != (uint64_t)(uintptr_t)_start ||
    kernel_end <= kernel_start ||
    kernel_file_end <= kernel_start ||
    boot_params->kernel_entry < kernel_start ||
    boot_params->kernel_entry >= kernel_file_end ||
    kernel_end > PHYS_MEMORY_END ||
        boot_params->kernel_image_size == 0 ||
        boot_params->kernel_image_size > UINT32_MAX - 511U ||
        boot_params->kernel_sector_count !=
            (boot_params->kernel_image_size + 511U) / 512U) {
        return 0;
    }

    const boot_memory_region_t* regions =
        (const boot_memory_region_t*)(uintptr_t)boot_params->memory_map;
    int kernel_covered = 0;
    for (uint32_t i = 0; i < boot_params->memory_map_count; ++i) {
        const boot_memory_region_t* region = &regions[i];
        uint64_t end;
        if (region->length == 0 ||
            region->base > UINT64_MAX - region->length ||
            region->type == 0) {
            return 0;
        }
        end = region->base + region->length;
        if (!(region->attributes & 1U)) continue;

        if (boot_params->boot_source == BOOT_SOURCE_UEFI &&
            region->type == 2 &&
            region->base <= kernel_start && end >= kernel_end) {
            kernel_covered = 1;
        }
        if (region->type == BOOT_MEMORY_USABLE &&
            region->base <= kernel_start && end >= kernel_end) {
            kernel_covered = 1;
        }
        if (boot_params->boot_source == BOOT_SOURCE_BIOS &&
            region->type != BOOT_MEMORY_USABLE &&
            region->base < kernel_end && end > kernel_start) {
            return 0;
        }
    }

    if (!kernel_covered) return 0;
    *regions_out = regions;
    return 1;
}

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

#if MEMORY_TEST
/* Test-only deterministic frame-allocation failure injection. This lets the
 * memory gate drive page-table allocation failures that would otherwise need
 * every physical frame in the machine. -1 disables injection. */
static int paging_test_fail_countdown = -1;

void paging_test_fail_after(int allocations) {
    paging_test_fail_countdown = allocations < 0 ? 0 : allocations;
}

void paging_test_clear_failure(void) {
    paging_test_fail_countdown = -1;
}

static int paging_should_fail(void) {
    if (paging_test_fail_countdown < 0) return 0;
    if (paging_test_fail_countdown == 0) return 1;
    paging_test_fail_countdown--;
    return 0;
}
#endif

/* Allocate a physical page frame */
/* Initialize frames only from enabled, firmware-reported usable regions. */
uint64_t paging_alloc_frame(void) {
#if MEMORY_TEST
    if (paging_should_fail()) return 0;
#endif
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
int paging_free_frame(uint64_t addr) {
    if (addr < PHYS_MEMORY_START || addr >= PHYS_MEMORY_END ||
        (addr & (PAGE_SIZE - 1)) != 0) {
        return -1;
    }

    uint64_t i = (addr - PHYS_MEMORY_START) / PAGE_SIZE;
    uint64_t byte_idx = i / 8;
    uint64_t bit_idx = i % 8;
    uint8_t mask = (uint8_t)(1U << bit_idx);

    if ((reserved_bitmap[byte_idx] & mask) ||
        !(frame_bitmap[byte_idx] & mask)) {
        return -1;
    }

    frame_bitmap[byte_idx] &= (uint8_t)~mask;
    return 0;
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

/* Initialize frames only from enabled, firmware-reported usable regions. */
int paging_init_allocator(const boot_params_t* boot_params) {
    const boot_memory_region_t* regions;
    if (!validate_boot_params(boot_params, &regions)) {
        serial_puts("[boot] Invalid boot parameters or firmware memory map\n");
        return 0;
    }

    uint64_t usable_bytes = 0;
    for (uint32_t i = 0; i < boot_params->memory_map_count; ++i) {
        const boot_memory_region_t* region = &regions[i];
        uint64_t base, end;
        if (!(region->attributes & 1U) ||
            region->type != BOOT_MEMORY_USABLE) {
            continue;
        }
        base = region->base;
        end = base + region->length;
        if (base < PHYS_MEMORY_START) base = PHYS_MEMORY_START;
        if (end > PHYS_MEMORY_END) end = PHYS_MEMORY_END;
        if (base < end) usable_bytes += end - base;
    }
    if (usable_bytes < BOOT_MIN_USABLE_MEMORY) {
        serial_printf("[boot] Insufficient usable memory: %lu KiB found, at least %lu KiB required\n",
                      (unsigned long)(usable_bytes / 1024ULL),
                      (unsigned long)(BOOT_MIN_USABLE_MEMORY / 1024ULL));
        return 0;
    }

    memset(frame_bitmap, 0xFF, sizeof(frame_bitmap));
    memset(reserved_bitmap, 0xFF, sizeof(reserved_bitmap));
    for (uint32_t i = 0; i < boot_params->memory_map_count; ++i) {
        const boot_memory_region_t* region = &regions[i];
        if ((region->attributes & 1U) &&
            region->type == BOOT_MEMORY_USABLE) {
            set_frame_range(region->base, region->base + region->length, 0);
            set_reserved_range(region->base, region->base + region->length, 0);
        }
    }
    for (uint32_t i = 0; i < boot_params->memory_map_count; ++i) {
        const boot_memory_region_t* region = &regions[i];
        if ((region->attributes & 1U) &&
            region->type != BOOT_MEMORY_USABLE) {
            reserve_frame_range(region->base, region->base + region->length);
        }
    }

    reserve_frame_range((uint64_t)(uintptr_t)__kernel_start,
                        (uint64_t)(uintptr_t)__kernel_end);
    reserve_frame_range((uint64_t)(uintptr_t)boot_params,
                        (uint64_t)(uintptr_t)boot_params + sizeof(*boot_params));
    reserve_frame_range(boot_params->memory_map,
                        boot_params->memory_map +
                            (uint64_t)boot_params->memory_map_count *
                                sizeof(boot_memory_region_t));
    reserve_frame_range(0x00070000, 0x00076000);
    /* Mark bootloader identity-mapped low range as allocated to prevent
     * paging_alloc_frame() from returning frames that overlap with
     * bootloader huge-page mappings. */
    reserve_frame_range(0x100000, 0x00800000);
    /* Keep firmware MMIO windows out of the RAM allocator even if a
     * firmware map incorrectly describes them as usable. */
    reserve_frame_range(0xFEC00000, 0xFEC01000);
    reserve_frame_range(0xFEE00000, 0xFEE01000);

    if (paging_free_frames() == 0) {
        serial_puts("[boot] No allocatable frames in the supported physical range\n");
        return 0;
    }

    serial_puts("[boot] Validated firmware memory map; usable frame allocator range=");
    paging_puthex64(PHYS_MEMORY_START);
    serial_puts("..");
    paging_puthex64(PHYS_MEMORY_END);
    serial_puts("\n");
    serial_printf("[boot] contract v%u source=%s\n",
                  (unsigned)boot_params->version,
                  boot_params->boot_source == BOOT_SOURCE_UEFI ? "UEFI" : "BIOS");
    if (boot_params->fb.available) {
        serial_printf("[boot] framebuffer=%lux%lu bpp=%u pitch=%lu base=%lx\n",
                      (unsigned long)boot_params->fb.width,
                      (unsigned long)boot_params->fb.height,
                      (unsigned)boot_params->fb.bpp,
                      (unsigned long)boot_params->fb.pitch,
                      (unsigned long)boot_params->fb.base);
    } else {
        serial_puts("[boot] framebuffer=unavailable (legacy text console)\n");
    }
    serial_printf("[boot] kernel signature=%s tcg2 event log=%s\n",
                  boot_params->signature.present ? "present" : "absent",
                  boot_params->tcg2_event_log_format == BOOT_EVENTLOG_FORMAT_NONE
                      ? "absent"
                      : "present");
    return 1;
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
int paging_free_frame_at(uint64_t paddr) {
    if (paddr == 0) return -1;
    return paging_free_frame(paddr);
}
