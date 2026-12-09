#ifndef BOOT_CONTRACT_H
#define BOOT_CONTRACT_H

#include <stddef.h>
#include <stdint.h>

#define BOOT_PARAMS_MAGIC 0x41564F4EU
#define BOOT_PARAMS_VERSION 3U
#define BOOT_PARAMS_PHYS_ADDR 0x4F00U
#define BOOT_E820_MAP_PHYS_ADDR 0x5000U
#define BOOT_MEMORY_MAP_MAX_ENTRIES 256U
#define BOOT_MEMORY_USABLE 1U
#define BOOT_MEMORY_RESERVED 2U
#define BOOT_SOURCE_BIOS 0U
#define BOOT_SOURCE_UEFI 1U

/* Framebuffer handoff. The UEFI loader fills this from GOP; the BIOS loader
 * reports `available = 0` until the VBE path exists (P2). */
#define BOOT_FB_MAX_DIMENSION 16384U

/* Kernel signature record (T0 Secure Boot). A present record describes a
 * detached RSA-2048 PKCS#1 v1.5 / SHA-256 signature over the kernel file image.
 * The signature blob starts with the 16-byte `novat_sig_header_t` below and is
 * produced by `scripts/python/novat-sign.py`. */
#define BOOT_SIG_ALG_NONE 0U
#define BOOT_SIG_ALG_RSA2048_SHA256 1U
#define BOOT_SIG_ALG_MAX BOOT_SIG_ALG_RSA2048_SHA256
#define BOOT_SIG_MAX_SIZE (1024U * 1024U)
#define BOOT_SIG_MAGIC 0x4749534EU /* "NSIG" */
#define BOOT_SIG_FORMAT_VERSION 1U
#define BOOT_SIG_RSA2048_BYTES 256U
#define BOOT_SIG_BLOB_SIZE (16U + BOOT_SIG_RSA2048_BYTES)

/* Header of the detached signature blob. The RSA signature follows it. */
typedef struct __attribute__((packed)) {
    uint32_t magic;      /* BOOT_SIG_MAGIC */
    uint16_t version;    /* BOOT_SIG_FORMAT_VERSION */
    uint16_t algorithm;  /* BOOT_SIG_ALG_* */
    uint32_t image_size; /* Bytes covered by the signature */
    uint32_t key_id;     /* Identifier of the signing key */
} novat_sig_header_t;

/* TCG2 event-log handoff, reserved for the T2 measured-boot work. */
#define BOOT_EVENTLOG_FORMAT_NONE 0U
#define BOOT_EVENTLOG_FORMAT_TCG2_SHA256 1U
#define BOOT_EVENTLOG_FORMAT_MAX BOOT_EVENTLOG_FORMAT_TCG2_SHA256

typedef struct __attribute__((packed)) {
    uint64_t base;
    uint64_t length;
    uint32_t type;
    uint32_t attributes;
} boot_memory_region_t;

typedef struct __attribute__((packed)) {
    uint64_t base;      /* Physical address of the framebuffer */
    uint32_t width;     /* Width in pixels */
    uint32_t height;    /* Height in pixels */
    uint32_t pitch;     /* Bytes per scanline */
    uint8_t  bpp;       /* Bits per pixel: 15, 16, 24, or 32 */
    uint8_t  available; /* 1 if framebuffer information is valid */
    uint8_t  pad[2];
} boot_fb_info_t;

typedef struct __attribute__((packed)) {
    uint32_t present;        /* 1 if the signature record is valid */
    uint32_t algorithm;      /* BOOT_SIG_ALG_* */
    uint64_t image_base;     /* Physical start of the signed image */
    uint64_t image_size;     /* Signed byte count (kernel file size) */
    uint64_t signature;      /* Physical address of the signature blob */
    uint32_t signature_size; /* Signature blob size in bytes */
    uint32_t reserved;
} boot_signature_info_t;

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
    uint32_t acpi_rsdp; /* Physical RSDP address, zero when unavailable */
    boot_fb_info_t fb;
    boot_signature_info_t signature;
    uint64_t tcg2_event_log;        /* Physical address of the TCG2 event log */
    uint32_t tcg2_event_log_size;   /* Event-log size in bytes */
    uint32_t tcg2_event_log_format; /* BOOT_EVENTLOG_FORMAT_* */
} boot_params_t;

/* The BIOS loader lays this struct out by hand in assembly; keep the C
 * definition in lockstep so a field change cannot silently misalign the
 * handoff. */
#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(boot_fb_info_t) == 24, "boot_fb_info_t must stay 24 bytes");
_Static_assert(sizeof(boot_signature_info_t) == 40,
               "boot_signature_info_t must stay 40 bytes");
_Static_assert(sizeof(novat_sig_header_t) == 16,
               "novat_sig_header_t must stay 16 bytes");
_Static_assert(BOOT_SIG_BLOB_SIZE == 272, "signature blob must stay 272 bytes");
_Static_assert(sizeof(boot_params_t) == 152, "boot_params_t must stay 152 bytes");
_Static_assert(offsetof(boot_params_t, fb) == 72,
               "boot_params_t.fb must start at offset 72");
_Static_assert(offsetof(boot_params_t, signature) == 96,
               "boot_params_t.signature must start at offset 96");
_Static_assert(offsetof(boot_params_t, acpi_rsdp) == 68,
               "boot_params_t.acpi_rsdp must start at offset 68");
_Static_assert(offsetof(boot_params_t, tcg2_event_log) == 136,
               "boot_params_t.tcg2_event_log must start at offset 136");
#endif

#endif
