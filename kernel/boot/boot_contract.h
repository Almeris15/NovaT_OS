#ifndef BOOT_CONTRACT_H
#define BOOT_CONTRACT_H

#include <stdint.h>

#define BOOT_PARAMS_MAGIC 0x41564F4EU
#define BOOT_PARAMS_VERSION 2U
#define BOOT_PARAMS_PHYS_ADDR 0x4F00U
#define BOOT_E820_MAP_PHYS_ADDR 0x5000U
#define BOOT_MEMORY_MAP_MAX_ENTRIES 256U
#define BOOT_MEMORY_USABLE 1U
#define BOOT_MEMORY_RESERVED 2U
#define BOOT_SOURCE_BIOS 0U
#define BOOT_SOURCE_UEFI 1U

typedef struct __attribute__((packed)) {
    uint64_t base;
    uint64_t length;
    uint32_t type;
    uint32_t attributes;
} boot_memory_region_t;

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t version;
    uint16_t size;
    uint64_t memory_map;
    uint32_t memory_map_count;
    uint32_t memory_map_entry_size;
    uint64_t kernel_phys_start;
    uint64_t kernel_image_size;
    uint32_t kernel_sector_count;
    uint32_t boot_drive;
    uint64_t kernel_memory_end;
    uint64_t kernel_entry;
    uint32_t boot_source;
    uint32_t reserved;
} boot_params_t;

/* Framebuffer info passed from bootloader (UEFI GOP or BIOS VBE) */
typedef struct __attribute__((packed)) {
    uint64_t base;      /* Physical address of framebuffer */
    uint32_t width;     /* Width in pixels */
    uint32_t height;    /* Height in pixels */
    uint32_t pitch;     /* Bytes per scanline */
    uint8_t  bpp;       /* Bits per pixel */
    uint8_t  available; /* 1 if framebuffer info is valid */
    uint8_t  pad[2];
} boot_fb_info_t;

#endif
