#include <stdint.h>
#include "kernel/boot/boot_contract.h"
#include "kernel/boot/tcg2_eventlog.h"
/* Project-owned public key compiled into the loader image. The build generates
 * this header from the signing key (`scripts/python/novat-sign.py`), so a
 * loader can never be built without a trusted key to check the kernel against. */
#include "trusted_kernel_key.h"

#define EFIAPI __attribute__((ms_abi))
#define EFI_ERROR_BIT (1ULL << 63)
#define EFI_BUFFER_TOO_SMALL (EFI_ERROR_BIT | 5U)
#define EFI_NOT_FOUND (EFI_ERROR_BIT | 14U)
#define EFI_PAGE_SIZE 4096U
#define EFI_ALLOCATE_MAX_ADDRESS 1U
#define EFI_ALLOCATE_ADDRESS 2U
#define EFI_LOADER_DATA 2U
#define EFI_BOOT_SERVICES_CODE 3U
#define EFI_BOOT_SERVICES_DATA 4U
#define EFI_CONVENTIONAL_MEMORY 7U
#define EFI_MEMORY_RUNTIME (1ULL << 63)
#define UEFI_MAP_BYTES (BOOT_MEMORY_MAP_MAX_ENTRIES * sizeof(boot_memory_region_t))
#define UEFI_KERNEL_START 0x100000ULL
#define UEFI_MAX_ADDRESS 0xFFFFFFFFULL
#define UEFI_PAGE_TABLE_COUNT 6U
#define UEFI_STACK_PAGES 4U
#define TCG2_EVENT_LOG_FORMAT_TCG_2 2U

#ifndef KERNEL_IMAGE_SIZE
#error KERNEL_IMAGE_SIZE must be supplied by the build
#endif
#ifndef KERNEL_MEMORY_END
#error KERNEL_MEMORY_END must be supplied by the build
#endif
#ifndef KERNEL_ENTRY
#error KERNEL_ENTRY must be supplied by the build
#endif
#ifndef UEFI_TEST_STALE_KEY
#define UEFI_TEST_STALE_KEY 0
#endif
/* Fault injection for `make uefi-map-test`:
 *   0 = none, 1 = malformed descriptor size, 2 = kernel range not covered. */
#ifndef UEFI_TEST_MAP_FAULT
#define UEFI_TEST_MAP_FAULT 0
#endif

typedef uint64_t EFI_STATUS;
typedef void* EFI_HANDLE;
typedef uint16_t EFI_CHAR16;
typedef struct { uint32_t a; uint16_t b, c; uint8_t d[8]; } EFI_GUID;
typedef struct {
    uint64_t signature;
    uint32_t revision, header_size, crc32, reserved;
} EFI_TABLE_HEADER;

typedef EFI_STATUS (EFIAPI *EFI_ALLOCATE_PAGES)(
    uint32_t, uint32_t, uint64_t, uint64_t*);
typedef EFI_STATUS (EFIAPI *EFI_FREE_PAGES)(uint64_t, uint64_t);
typedef EFI_STATUS (EFIAPI *EFI_GET_MEMORY_MAP)(
    uint64_t*, void*, uint64_t*, uint64_t*, uint32_t*);
typedef EFI_STATUS (EFIAPI *EFI_ALLOCATE_POOL)(uint32_t, uint64_t, void**);
typedef EFI_STATUS (EFIAPI *EFI_FREE_POOL)(void*);
typedef EFI_STATUS (EFIAPI *EFI_HANDLE_PROTOCOL)(
    EFI_HANDLE, EFI_GUID*, void**);
typedef EFI_STATUS (EFIAPI *EFI_EXIT_BOOT_SERVICES)(EFI_HANDLE, uint64_t);
typedef EFI_STATUS (EFIAPI *EFI_LOCATE_PROTOCOL)(EFI_GUID*, void*, void**);
typedef struct __attribute__((packed)) {
    uint32_t header_size;
    uint16_t header_version;
    uint32_t pcr_index;
    uint32_t event_type;
} EFI_TCG2_EVENT_HEADER;
typedef struct __attribute__((packed)) {
    uint32_t size;
    EFI_TCG2_EVENT_HEADER header;
    uint8_t event[1];
} EFI_TCG2_EVENT;
typedef EFI_STATUS (EFIAPI *EFI_TCG2_GET_EVENT_LOG)(
    void*, uint32_t, uint64_t*, uint64_t*, uint8_t*);
typedef EFI_STATUS (EFIAPI *EFI_TCG2_HASH_LOG_EXTEND_EVENT)(
    void*, uint64_t, uint64_t, uint64_t, EFI_TCG2_EVENT*);
typedef struct {
    void* get_capability;
    EFI_TCG2_GET_EVENT_LOG get_event_log;
    EFI_TCG2_HASH_LOG_EXTEND_EVENT hash_log_extend_event;
    void* submit_command;
    void* get_active_pcr_banks;
    void* set_active_pcr_banks;
    void* get_result_of_set_active_pcr_banks;
} EFI_TCG2_PROTOCOL;

typedef struct {
    EFI_TABLE_HEADER header;
    void* raise_tpl;
    void* restore_tpl;
    EFI_ALLOCATE_PAGES allocate_pages;
    EFI_FREE_PAGES free_pages;
    EFI_GET_MEMORY_MAP get_memory_map;
    EFI_ALLOCATE_POOL allocate_pool;
    EFI_FREE_POOL free_pool;
    void* create_event;
    void* set_timer;
    void* wait_for_event;
    void* signal_event;
    void* close_event;
    void* check_event;
    void* install_protocol_interface;
    void* reinstall_protocol_interface;
    void* uninstall_protocol_interface;
    EFI_HANDLE_PROTOCOL handle_protocol;
    void* reserved;
    void* register_protocol_notify;
    void* locate_handle;
    void* locate_device_path;
    void* install_configuration_table;
    void* load_image;
    void* start_image;
    void* exit;
    void* unload_image;
    EFI_EXIT_BOOT_SERVICES exit_boot_services;
    void* get_next_monotonic_count;
    void* stall;
    void* set_watchdog_timer;
    void* connect_controller;
    void* disconnect_controller;
    void* open_protocol;
    void* close_protocol;
    void* open_protocol_information;
    void* protocols_per_handle;
    void* locate_handle_buffer;
    EFI_LOCATE_PROTOCOL locate_protocol;
} EFI_BOOT_SERVICES;

typedef EFI_STATUS (EFIAPI *EFI_OUTPUT_STRING)(void*, EFI_CHAR16*);
typedef struct {
    void* reset;
    EFI_OUTPUT_STRING output_string;
} EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL;

typedef struct {
    uint32_t revision;
    uint32_t padding;
    EFI_HANDLE parent_handle;
    void* system_table;
    EFI_HANDLE device_handle;
    void* file_path;
    void* reserved;
    uint32_t load_options_size;
    uint32_t padding2;
    void* load_options;
    void* image_base;
    uint64_t image_size;
    uint32_t image_code_type;
    uint32_t image_data_type;
    void* unload;
} EFI_LOADED_IMAGE_PROTOCOL;

typedef struct {
    uint64_t revision;
    void* open_volume;
} EFI_SIMPLE_FILE_SYSTEM_PROTOCOL;

typedef struct EFI_FILE_PROTOCOL EFI_FILE_PROTOCOL;
typedef EFI_STATUS (EFIAPI *EFI_FILE_OPEN)(
    EFI_FILE_PROTOCOL*, EFI_FILE_PROTOCOL**, EFI_CHAR16*, uint64_t, uint64_t);
typedef EFI_STATUS (EFIAPI *EFI_FILE_CLOSE)(EFI_FILE_PROTOCOL*);
typedef EFI_STATUS (EFIAPI *EFI_FILE_READ)(
    EFI_FILE_PROTOCOL*, uint64_t*, void*);
typedef EFI_STATUS (EFIAPI *EFI_FILE_GET_INFO)(
    EFI_FILE_PROTOCOL*, EFI_GUID*, uint64_t*, void*);
struct EFI_FILE_PROTOCOL {
    uint64_t revision;
    EFI_FILE_OPEN open;
    EFI_FILE_CLOSE close;
    void* delete_file;
    EFI_FILE_READ read;
    void* write;
    void* get_position;
    void* set_position;
    EFI_FILE_GET_INFO get_info;
};

typedef EFI_STATUS (EFIAPI *EFI_OPEN_VOLUME)(
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL*, EFI_FILE_PROTOCOL**);

typedef struct {
    EFI_TABLE_HEADER header;
    EFI_CHAR16* firmware_vendor;
    uint32_t firmware_revision;
    uint32_t padding;
    EFI_HANDLE console_in_handle;
    void* console_in;
    EFI_HANDLE console_out_handle;
    EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL* console_out;
    EFI_HANDLE standard_error_handle;
    void* standard_error;
    void* runtime_services;
    EFI_BOOT_SERVICES* boot_services;
    uint64_t number_of_table_entries;
    void* configuration_table;
} EFI_SYSTEM_TABLE;

typedef struct {
    uint32_t type;
    uint32_t padding;
    uint64_t physical_start;
    uint64_t virtual_start;
    uint64_t number_of_pages;
    uint64_t attributes;
} EFI_MEMORY_DESCRIPTOR;

typedef struct {
    uint64_t size;
    uint64_t file_size;
    uint64_t physical_size;
} EFI_FILE_INFO;

typedef struct {
    EFI_GUID guid;
    void* table;
} EFI_CONFIGURATION_TABLE;

typedef struct {
    uint32_t red_mask;
    uint32_t green_mask;
    uint32_t blue_mask;
    uint32_t reserved_mask;
} EFI_PIXEL_BITMASK;

typedef struct {
    uint32_t version;
    uint32_t horizontal_resolution;
    uint32_t vertical_resolution;
    uint32_t pixel_format;
    EFI_PIXEL_BITMASK pixel_information;
    uint32_t pixels_per_scan_line;
} EFI_GRAPHICS_OUTPUT_MODE_INFORMATION;

typedef struct {
    uint32_t max_mode;
    uint32_t mode;
    uint64_t size_of_info;
    EFI_GRAPHICS_OUTPUT_MODE_INFORMATION* info;
    uint64_t frame_buffer_base;
    uint64_t frame_buffer_size;
} EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE;

typedef struct {
    void* query_mode;
    void* set_mode;
    void* blt;
    EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE* mode;
} EFI_GRAPHICS_OUTPUT_PROTOCOL;

typedef EFI_STATUS (EFIAPI *EFI_GOP_QUERY_MODE)(
    EFI_GRAPHICS_OUTPUT_PROTOCOL*, uint32_t, uint64_t*,
    EFI_GRAPHICS_OUTPUT_MODE_INFORMATION**);

static EFI_GUID graphics_output_guid = {
    0x9042A9DE, 0x23DC, 0x4A38, {0x96, 0xFB, 0x7A, 0xDE, 0xD0, 0x80, 0x51, 0x6A}
};

static EFI_GUID loaded_image_guid = {
    0x5B1B31A1, 0x9562, 0x11D2, {0x8E, 0x3F, 0x00, 0xA0, 0xC9, 0x69, 0x72, 0x3B}
};
static EFI_GUID file_system_guid = {
    0x964E5B22, 0x6459, 0x11D2, {0x8E, 0x39, 0x00, 0xA0, 0xC9, 0x69, 0x72, 0x3B}
};
static EFI_GUID file_info_guid = {
    0x09576E92, 0x6D3F, 0x11D2, {0x8E, 0x39, 0x00, 0xA0, 0xC9, 0x69, 0x72, 0x3B}
};
static EFI_GUID tcg2_protocol_guid = {
    0x607F766C, 0x7455, 0x42BE, {0x93, 0x0B, 0xE4, 0xD7, 0x6D, 0xB2, 0x72, 0x0F}
};
static EFI_GUID acpi20_table_guid = {
    0x8868E871, 0xE4F1, 0x11D3, {0xBC, 0x22, 0x00, 0x80, 0xC7, 0x3C, 0x88, 0x81}
};
static EFI_GUID acpi10_table_guid = {
    0xEB9D2D30, 0x2D88, 0x11D3, {0x9A, 0x16, 0x00, 0x90, 0x27, 0x3F, 0xC1, 0x4D}
};

static EFI_SYSTEM_TABLE* system_table;

static void print_ascii(const char* message) {
    EFI_CHAR16 wide[128];
    uint32_t i = 0;
    while (message[i] && i + 1 < sizeof(wide) / sizeof(wide[0])) {
        wide[i] = (uint8_t)message[i];
        ++i;
    }
    wide[i] = 0;
    system_table->console_out->output_string(system_table->console_out, wide);
}

static EFI_STATUS fail(const char* message, EFI_STATUS status) {
    print_ascii("NovaT UEFI loader: ");
    print_ascii(message);
    print_ascii("\r\n");
    return status;
}

/* ============================================================
 * Kernel image authentication (T0)
 *
 * The kernel file is signed with the project RSA-2048 key (PKCS#1 v1.5 over
 * SHA-256). Verification happens before ExitBootServices, and the loader
 * refuses to hand off an image whose signature is missing or wrong. This is
 * the loader half of the Secure Boot chain: firmware authenticates
 * BOOTX64.EFI, the loader authenticates kernel.bin.
 * ============================================================ */

#define RSA_LIMBS 32
#define RSA_WIDE_LIMBS (RSA_LIMBS * 2)
#define SHA256_DIGEST_BYTES 32
#define RSA_EXPONENT 65537U

typedef struct {
    uint32_t state[8];
    uint64_t length;
    uint8_t block[64];
    uint32_t used;
} sha256_context;

static const uint32_t sha256_k[64] = {
    0x428a2f98U, 0x71374491U, 0xb5c0fbcfU, 0xe9b5dba5U, 0x3956c25bU, 0x59f111f1U,
    0x923f82a4U, 0xab1c5ed5U, 0xd807aa98U, 0x12835b01U, 0x243185beU, 0x550c7dc3U,
    0x72be5d74U, 0x80deb1feU, 0x9bdc06a7U, 0xc19bf174U, 0xe49b69c1U, 0xefbe4786U,
    0x0fc19dc6U, 0x240ca1ccU, 0x2de92c6fU, 0x4a7484aaU, 0x5cb0a9dcU, 0x76f988daU,
    0x983e5152U, 0xa831c66dU, 0xb00327c8U, 0xbf597fc7U, 0xc6e00bf3U, 0xd5a79147U,
    0x06ca6351U, 0x14292967U, 0x27b70a85U, 0x2e1b2138U, 0x4d2c6dfcU, 0x53380d13U,
    0x650a7354U, 0x766a0abbU, 0x81c2c92eU, 0x92722c85U, 0xa2bfe8a1U, 0xa81a664bU,
    0xc24b8b70U, 0xc76c51a3U, 0xd192e819U, 0xd6990624U, 0xf40e3585U, 0x106aa070U,
    0x19a4c116U, 0x1e376c08U, 0x2748774cU, 0x34b0bcb5U, 0x391c0cb3U, 0x4ed8aa4aU,
    0x5b9cca4fU, 0x682e6ff3U, 0x748f82eeU, 0x78a5636fU, 0x84c87814U, 0x8cc70208U,
    0x90befffaU, 0xa4506cebU, 0xbef9a3f7U, 0xc67178f2U
};

static uint32_t rotr32(uint32_t value, uint32_t bits) {
    return (value >> bits) | (value << (32U - bits));
}

static void sha256_compress(sha256_context* ctx, const uint8_t* block) {
    uint32_t w[64];
    for (uint32_t i = 0; i < 16; ++i) {
        w[i] = ((uint32_t)block[i * 4] << 24) | ((uint32_t)block[i * 4 + 1] << 16) |
               ((uint32_t)block[i * 4 + 2] << 8) | (uint32_t)block[i * 4 + 3];
    }
    for (uint32_t i = 16; i < 64; ++i) {
        uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    uint32_t a = ctx->state[0], b = ctx->state[1], c = ctx->state[2], d = ctx->state[3];
    uint32_t e = ctx->state[4], f = ctx->state[5], g = ctx->state[6], h = ctx->state[7];
    for (uint32_t i = 0; i < 64; ++i) {
        uint32_t s1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
        uint32_t choose = (e & f) ^ (~e & g);
        uint32_t temp1 = h + s1 + choose + sha256_k[i] + w[i];
        uint32_t s0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
        uint32_t majority = (a & b) ^ (a & c) ^ (b & c);
        uint32_t temp2 = s0 + majority;
        h = g; g = f; f = e; e = d + temp1;
        d = c; c = b; b = a; a = temp1 + temp2;
    }
    ctx->state[0] += a; ctx->state[1] += b; ctx->state[2] += c; ctx->state[3] += d;
    ctx->state[4] += e; ctx->state[5] += f; ctx->state[6] += g; ctx->state[7] += h;
}

static void sha256_init(sha256_context* ctx) {
    ctx->state[0] = 0x6a09e667U; ctx->state[1] = 0xbb67ae85U;
    ctx->state[2] = 0x3c6ef372U; ctx->state[3] = 0xa54ff53aU;
    ctx->state[4] = 0x510e527fU; ctx->state[5] = 0x9b05688cU;
    ctx->state[6] = 0x1f83d9abU; ctx->state[7] = 0x5be0cd19U;
    ctx->length = 0;
    ctx->used = 0;
}

static void sha256_update(sha256_context* ctx, const void* data, uint64_t length) {
    const uint8_t* bytes = data;
    ctx->length += length;
    while (length > 0) {
        uint32_t take = 64U - ctx->used;
        if (take > length) take = (uint32_t)length;
        for (uint32_t i = 0; i < take; ++i) ctx->block[ctx->used + i] = bytes[i];
        ctx->used += take;
        bytes += take;
        length -= take;
        if (ctx->used == 64U) {
            sha256_compress(ctx, ctx->block);
            ctx->used = 0;
        }
    }
}

static void sha256_final(sha256_context* ctx, uint8_t out[SHA256_DIGEST_BYTES]) {
    uint64_t bits = ctx->length * 8U;
    uint8_t pad = 0x80;
    sha256_update(ctx, &pad, 1);
    uint8_t zero = 0;
    while (ctx->used != 56U) sha256_update(ctx, &zero, 1);
    uint8_t length_bytes[8];
    for (uint32_t i = 0; i < 8; ++i) {
        length_bytes[7 - i] = (uint8_t)(bits >> (i * 8));
    }
    sha256_update(ctx, length_bytes, 8);
    for (uint32_t i = 0; i < 8; ++i) {
        out[i * 4] = (uint8_t)(ctx->state[i] >> 24);
        out[i * 4 + 1] = (uint8_t)(ctx->state[i] >> 16);
        out[i * 4 + 2] = (uint8_t)(ctx->state[i] >> 8);
        out[i * 4 + 3] = (uint8_t)ctx->state[i];
    }
}

/* Convert 256 big-endian bytes into 32 little-endian 64-bit limbs. */
static void bn_from_be(const uint8_t* bytes, uint64_t* limbs) {
    for (uint32_t i = 0; i < RSA_LIMBS; ++i) {
        uint64_t value = 0;
        for (uint32_t j = 0; j < 8; ++j) value = (value << 8) | bytes[i * 8 + j];
        limbs[RSA_LIMBS - 1 - i] = value;
    }
}

static void bn_to_be(const uint64_t* limbs, uint8_t* bytes) {
    for (uint32_t i = 0; i < RSA_LIMBS; ++i) {
        uint64_t value = limbs[RSA_LIMBS - 1 - i];
        for (uint32_t j = 0; j < 8; ++j) {
            bytes[i * 8 + j] = (uint8_t)(value >> (56U - j * 8U));
        }
    }
}

/* out[64] = a[32] * b[32] (schoolbook, 128-bit accumulators). */
static void bn_mul(const uint64_t* a, const uint64_t* b, uint64_t* out) {
    for (uint32_t i = 0; i < RSA_WIDE_LIMBS; ++i) out[i] = 0;
    for (uint32_t i = 0; i < RSA_LIMBS; ++i) {
        uint64_t carry = 0;
        for (uint32_t j = 0; j < RSA_LIMBS; ++j) {
            __uint128_t acc = (__uint128_t)a[i] * b[j] + out[i + j] + carry;
            out[i + j] = (uint64_t)acc;
            carry = (uint64_t)(acc >> 64);
        }
        out[i + RSA_LIMBS] = carry;
    }
}

/* 1 when the 33-limb value `wide` is greater than or equal to `n`. */
static int bn_ge(const uint64_t* wide, const uint64_t* n) {
    if (wide[RSA_LIMBS] != 0) return 1;
    for (int i = RSA_LIMBS - 1; i >= 0; --i) {
        if (wide[i] > n[i]) return 1;
        if (wide[i] < n[i]) return 0;
    }
    return 1;
}

/* Compare two 32-limb values: -1, 0, or 1. */
static int bn_cmp32(const uint64_t* a, const uint64_t* b) {
    for (int i = RSA_LIMBS - 1; i >= 0; --i) {
        if (a[i] > b[i]) return 1;
        if (a[i] < b[i]) return -1;
    }
    return 0;
}

/* wide -= n, valid when wide >= n. */
static void bn_sub(uint64_t* wide, const uint64_t* n) {
    uint64_t borrow = 0;
    for (uint32_t i = 0; i < RSA_LIMBS; ++i) {
        __uint128_t diff = (__uint128_t)wide[i] - n[i] - borrow;
        wide[i] = (uint64_t)diff;
        borrow = (uint64_t)((diff >> 64) & 1U);
    }
    wide[RSA_LIMBS] -= borrow;
}

/* Reduce a 4096-bit product modulo n by shift-and-subtract. Simple, constant
 * shape, and small enough for a boot path: 17 reductions per verification. */
static void bn_mod_reduce(const uint64_t* wide, const uint64_t* n, uint64_t* out) {
    uint64_t remainder[RSA_LIMBS + 1];
    for (uint32_t i = 0; i <= RSA_LIMBS; ++i) remainder[i] = 0;
    for (int bit = RSA_WIDE_LIMBS * 64 - 1; bit >= 0; --bit) {
        uint64_t carry = (wide[bit / 64] >> (bit % 64)) & 1U;
        for (uint32_t i = 0; i <= RSA_LIMBS; ++i) {
            uint64_t next = remainder[i] >> 63;
            remainder[i] = (remainder[i] << 1) | carry;
            carry = next;
        }
        if (bn_ge(remainder, n)) bn_sub(remainder, n);
    }
    for (uint32_t i = 0; i < RSA_LIMBS; ++i) out[i] = remainder[i];
}

static void bn_mod_mul(const uint64_t* a, const uint64_t* b, const uint64_t* n,
                       uint64_t* out) {
    uint64_t wide[RSA_WIDE_LIMBS];
    bn_mul(a, b, wide);
    bn_mod_reduce(wide, n, out);
}

/* out = base^65537 mod n. */
static void bn_modexp_65537(const uint64_t* base, const uint64_t* n, uint64_t* out) {
    uint64_t acc[RSA_LIMBS];
    for (uint32_t i = 0; i < RSA_LIMBS; ++i) acc[i] = base[i];
    for (int bit = 15; bit >= 0; --bit) {
        bn_mod_mul(acc, acc, n, acc);
        if ((RSA_EXPONENT >> bit) & 1U) bn_mod_mul(acc, base, n, acc);
    }
    for (uint32_t i = 0; i < RSA_LIMBS; ++i) out[i] = acc[i];
}

/* Verify an RSA-2048 PKCS#1 v1.5 / SHA-256 signature over `message`. */
static int rsa2048_sha256_verify(const uint8_t* message, uint64_t length,
                                 const uint8_t* signature) {
    static const uint8_t digest_info[19] = {
        0x30, 0x31, 0x30, 0x0d, 0x06, 0x09, 0x60, 0x86, 0x48, 0x01,
        0x65, 0x03, 0x04, 0x02, 0x01, 0x05, 0x00, 0x04, 0x20
    };
    uint8_t digest[SHA256_DIGEST_BYTES];
    sha256_context ctx;
    sha256_init(&ctx);
    sha256_update(&ctx, message, length);
    sha256_final(&ctx, digest);

    uint64_t modulus[RSA_LIMBS];
    uint64_t value[RSA_LIMBS];
    bn_from_be(novat_kernel_key_modulus, modulus);
    bn_from_be(signature, value);
    /* s >= n can never be a valid signature. */
    if (bn_cmp32(value, modulus) >= 0) return 0;

    uint64_t recovered_limbs[RSA_LIMBS];
    bn_modexp_65537(value, modulus, recovered_limbs);
    uint8_t recovered[BOOT_SIG_RSA2048_BYTES];
    bn_to_be(recovered_limbs, recovered);

    uint8_t expected[BOOT_SIG_RSA2048_BYTES];
    uint32_t padding = BOOT_SIG_RSA2048_BYTES - 3U - sizeof(digest_info) -
                       SHA256_DIGEST_BYTES;
    expected[0] = 0x00;
    expected[1] = 0x01;
    for (uint32_t i = 0; i < padding; ++i) expected[2 + i] = 0xFF;
    expected[2 + padding] = 0x00;
    for (uint32_t i = 0; i < sizeof(digest_info); ++i) {
        expected[3 + padding + i] = digest_info[i];
    }
    for (uint32_t i = 0; i < SHA256_DIGEST_BYTES; ++i) {
        expected[3 + padding + sizeof(digest_info) + i] = digest[i];
    }

    uint8_t difference = 0;
    for (uint32_t i = 0; i < BOOT_SIG_RSA2048_BYTES; ++i) {
        difference |= (uint8_t)(recovered[i] ^ expected[i]);
    }
    return difference == 0;
}

/* Validate a detached signature blob and the image it covers. */
static int verify_kernel_signature(const uint8_t* image, uint64_t image_size,
                                   const uint8_t* blob) {
    novat_sig_header_t header;
    for (uint32_t i = 0; i < sizeof(header); ++i) ((uint8_t*)&header)[i] = blob[i];
    if (header.magic != BOOT_SIG_MAGIC ||
        header.version != BOOT_SIG_FORMAT_VERSION ||
        header.algorithm != BOOT_SIG_ALG_RSA2048_SHA256 ||
        header.image_size != image_size) {
        return 0;
    }
    return rsa2048_sha256_verify(image, image_size,
                                 blob + sizeof(novat_sig_header_t));
}


static int allocate_pages(EFI_BOOT_SERVICES* bs, uint32_t policy,
                          uint64_t address, uint64_t pages, void** result) {
    EFI_STATUS status = bs->allocate_pages(policy, EFI_LOADER_DATA, pages, &address);
    if (status != 0) return 0;
    *result = (void*)(uintptr_t)address;
    return 1;
}

static int read_kernel(EFI_BOOT_SERVICES* bs, EFI_HANDLE image_handle,
                       void** root_out, EFI_FILE_PROTOCOL** kernel_file_out) {
    void* interface = 0;
    EFI_STATUS status = bs->handle_protocol(
        image_handle, &loaded_image_guid, &interface);
    if (status != 0 || !interface) return 0;

    EFI_LOADED_IMAGE_PROTOCOL* loaded_image = interface;
    status = bs->handle_protocol(
        loaded_image->device_handle, &file_system_guid, &interface);
    if (status != 0 || !interface) return 0;

    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL* file_system = interface;
    EFI_FILE_PROTOCOL* root = 0;
    status = ((EFI_OPEN_VOLUME)file_system->open_volume)(file_system, &root);
    if (status != 0 || !root) return 0;

    static EFI_CHAR16 kernel_path[] = {'\\', 'k', 'e', 'r', 'n', 'e', 'l', '.', 'b', 'i', 'n', 0};
    EFI_FILE_PROTOCOL* kernel_file = 0;
    status = root->open(root, &kernel_file, kernel_path, 1, 0);
    if (status != 0 || !kernel_file) return 0;
    *root_out = root;
    *kernel_file_out = kernel_file;
    return 1;
}

/* Read the detached signature blob (`\kernel.sig`) into a loader page. */
static int read_signature_blob(EFI_BOOT_SERVICES* bs, EFI_FILE_PROTOCOL* root,
                               void** blob_out) {
    static EFI_CHAR16 signature_path[] = {
        '\\', 'k', 'e', 'r', 'n', 'e', 'l', '.', 's', 'i', 'g', 0
    };
    EFI_FILE_PROTOCOL* signature_file = 0;
    if (root->open(root, &signature_file, signature_path, 1, 0) != 0 ||
        !signature_file) {
        return 0;
    }

    uint64_t info_size = 0;
    EFI_STATUS status = signature_file->get_info(
        signature_file, &file_info_guid, &info_size, 0);
    if (status != EFI_BUFFER_TOO_SMALL || info_size < sizeof(EFI_FILE_INFO)) {
        signature_file->close(signature_file);
        return 0;
    }
    EFI_FILE_INFO* file_info = 0;
    status = bs->allocate_pool(EFI_LOADER_DATA, info_size, (void**)&file_info);
    if (status != 0) {
        signature_file->close(signature_file);
        return 0;
    }
    status = signature_file->get_info(
        signature_file, &file_info_guid, &info_size, file_info);
    uint64_t file_size = file_info->file_size;
    bs->free_pool(file_info);
    if (status != 0 || file_size != BOOT_SIG_BLOB_SIZE) {
        signature_file->close(signature_file);
        return 0;
    }

    void* blob = 0;
    if (!allocate_pages(bs, EFI_ALLOCATE_MAX_ADDRESS, UEFI_MAX_ADDRESS, 1, &blob)) {
        signature_file->close(signature_file);
        return 0;
    }
    uint64_t read_size = file_size;
    status = signature_file->read(signature_file, &read_size, blob);
    signature_file->close(signature_file);
    if (status != 0 || read_size != file_size) return 0;
    *blob_out = blob;
    return 1;
}

static int normalize_memory_map(
    const void* raw_map, uint64_t map_size, uint64_t descriptor_size,
    boot_memory_region_t* regions, uint32_t* region_count) {
    if (descriptor_size < sizeof(EFI_MEMORY_DESCRIPTOR) ||
        map_size % descriptor_size != 0) return 0;
    uint32_t count = 0;
    uint64_t descriptor_count = map_size / descriptor_size;
    for (uint64_t i = 0; i < descriptor_count; ++i) {
        const EFI_MEMORY_DESCRIPTOR* descriptor =
            (const EFI_MEMORY_DESCRIPTOR*)((const uint8_t*)raw_map +
                                           i * descriptor_size);
        if (descriptor->number_of_pages == 0 ||
            descriptor->number_of_pages > UINT64_MAX / EFI_PAGE_SIZE) continue;
        uint64_t length = descriptor->number_of_pages * EFI_PAGE_SIZE;
        uint64_t base = descriptor->physical_start;
        if (base > UINT64_MAX - length) return 0;
        uint64_t end = base + length;
        if (base >= 0x100000000ULL) continue;
        if (end > 0x100000000ULL) end = 0x100000000ULL;
        length = end - base;
        if (length == 0) continue;

        uint32_t type = BOOT_MEMORY_RESERVED;
        if (!(descriptor->attributes & EFI_MEMORY_RUNTIME) &&
            (descriptor->type == EFI_CONVENTIONAL_MEMORY ||
             descriptor->type == EFI_BOOT_SERVICES_CODE ||
             descriptor->type == EFI_BOOT_SERVICES_DATA)) {
            type = BOOT_MEMORY_USABLE;
        }

        if (count != 0 &&
            regions[count - 1].type == type &&
            regions[count - 1].attributes == 1 &&
            regions[count - 1].base + regions[count - 1].length == base) {
            regions[count - 1].length += length;
            continue;
        }
        if (count == BOOT_MEMORY_MAP_MAX_ENTRIES) return 0;
        regions[count].base = base;
        regions[count].length = length;
        regions[count].type = type;
        regions[count].attributes = 1;
        ++count;
    }
    *region_count = count;
    return count != 0;
}

static void zero_bytes(void* memory, uint64_t size) {
    uint8_t* bytes = memory;
    for (uint64_t i = 0; i < size; ++i) bytes[i] = 0;
}

static int guid_equal(const EFI_GUID* left, const EFI_GUID* right) {
    if (left->a != right->a || left->b != right->b || left->c != right->c) {
        return 0;
    }
    for (uint32_t i = 0; i < sizeof(left->d); ++i) {
        if (left->d[i] != right->d[i]) return 0;
    }
    return 1;
}

static uint32_t find_acpi_rsdp(EFI_SYSTEM_TABLE* st) {
    EFI_CONFIGURATION_TABLE* tables = st->configuration_table;
    if (!tables) return 0;
    for (uint64_t i = 0; i < st->number_of_table_entries; ++i) {
        if (guid_equal(&tables[i].guid, &acpi20_table_guid)) {
            uint64_t address = (uint64_t)(uintptr_t)tables[i].table;
            if (address != 0 && address <= UINT32_MAX) return (uint32_t)address;
        }
    }
    for (uint64_t i = 0; i < st->number_of_table_entries; ++i) {
        if (guid_equal(&tables[i].guid, &acpi10_table_guid)) {
            uint64_t address = (uint64_t)(uintptr_t)tables[i].table;
            if (address != 0 && address <= UINT32_MAX) return (uint32_t)address;
        }
    }
    return 0;
}

static int tcg2_event_log_size(const uint8_t* log, uint64_t last_entry,
                               uint32_t* size_out) {
    uint64_t base = (uint64_t)(uintptr_t)log;
    if (!log || !size_out || last_entry < base ||
        last_entry - base >= TCG2_EVENT_LOG_MAX_SIZE) return 0;
    uint32_t last_offset = (uint32_t)(last_entry - base);
    if (last_offset == 0) return 0;

    tcg2_event_algorithm_t algorithms[TCG2_EVENT_LOG_MAX_ALGORITHMS];
    uint32_t algorithm_count = 0;
    uint32_t first_entry_size = 0;
    if (!tcg2_parse_spec_id(log, last_offset + 1U, algorithms,
                            &algorithm_count, &first_entry_size)) return 0;

    uint32_t offset = first_entry_size;
    while (offset <= last_offset) {
        tcg2_event_view_t view;
        if (!tcg2_parse_event2(log + offset,
                               TCG2_EVENT_LOG_MAX_SIZE - offset,
                               algorithms, algorithm_count, &view)) return 0;
        if (offset == last_offset) {
            *size_out = offset + view.record_size;
            return *size_out <= TCG2_EVENT_LOG_MAX_SIZE;
        }
        if (offset > last_offset ||
            view.record_size > last_offset - offset) return 0;
        offset += view.record_size;
    }
    return 0;
}

static int prepare_tcg2_handoff(EFI_BOOT_SERVICES* bs, const void* kernel,
                                uint64_t kernel_size, uint64_t* log_address,
                                uint32_t* log_size) {
    EFI_TCG2_PROTOCOL* protocol = 0;
    EFI_STATUS status = bs->locate_protocol(
        &tcg2_protocol_guid, 0, (void**)&protocol);
    if (status == EFI_NOT_FOUND) {
        print_ascii("NovaT UEFI loader: TCG2 unavailable; measured boot disabled\r\n");
        return 1;
    }
    if (status != 0 || !protocol || !protocol->get_event_log ||
        !protocol->hash_log_extend_event) {
        fail("invalid TCG2 protocol", status);
        return 0;
    }

    uint8_t event_storage[sizeof(uint32_t) + sizeof(EFI_TCG2_EVENT_HEADER) +
                          sizeof(TCG2_LOADER_EVENT) - 1U];
    EFI_TCG2_EVENT* event = (EFI_TCG2_EVENT*)event_storage;
    event->size = (uint32_t)(sizeof(uint32_t) +
                            sizeof(EFI_TCG2_EVENT_HEADER) +
                            sizeof(TCG2_LOADER_EVENT) - 1U);
    event->header.header_size = sizeof(EFI_TCG2_EVENT_HEADER);
    event->header.header_version = 1U;
    event->header.pcr_index = TCG2_PCR_LOADER;
    event->header.event_type = TCG2_EV_EFI_ACTION;
    for (uint32_t i = 0; i < sizeof(TCG2_LOADER_EVENT) - 1U; ++i) {
        event->event[i] = (uint8_t)TCG2_LOADER_EVENT[i];
    }
    status = protocol->hash_log_extend_event(
        protocol, 0, (uint64_t)(uintptr_t)kernel, kernel_size, event);
    if (status != 0) {
        fail("kernel image measurement failed", status);
        return 0;
    }

    uint64_t firmware_log = 0;
    uint64_t last_entry = 0;
    uint8_t truncated = 0;
    status = protocol->get_event_log(
        protocol, TCG2_EVENT_LOG_FORMAT_TCG_2,
        &firmware_log, &last_entry, &truncated);
    if (status != 0 || !firmware_log || truncated) {
        fail("TCG2 event log unavailable or truncated", status);
        return 0;
    }

    uint32_t used_size = 0;
    if (!tcg2_event_log_size((const uint8_t*)(uintptr_t)firmware_log,
                             last_entry, &used_size)) {
        fail("invalid or oversized TCG2 event log", 0);
        return 0;
    }

    uint64_t allocation_size = TCG2_EVENT_LOG_MAX_SIZE;
    uint64_t pages = allocation_size / EFI_PAGE_SIZE;
    void* copy = 0;
    if (!allocate_pages(bs, EFI_ALLOCATE_MAX_ADDRESS, UEFI_MAX_ADDRESS,
                        pages, &copy)) {
        fail("cannot preserve TCG2 event log", 0);
        return 0;
    }
    for (uint32_t i = 0; i < used_size; ++i) {
        ((uint8_t*)copy)[i] = ((const uint8_t*)(uintptr_t)firmware_log)[i];
    }

    *log_address = (uint64_t)(uintptr_t)copy;
    *log_size = used_size;
    print_ascii("NovaT UEFI loader: kernel measured into PCR 4\r\n");
    return 1;
}

static void print_number(uint64_t value) {
    EFI_CHAR16 wide[24];
    char digits[24];
    uint32_t count = 0;
    uint32_t idx = 0;
    if (value == 0) digits[count++] = '0';
    while (value > 0 && count < sizeof(digits)) {
        digits[count++] = (char)('0' + (value % 10));
        value /= 10;
    }
    while (count > 0 && idx + 1 < sizeof(wide) / sizeof(wide[0])) {
        wide[idx++] = (EFI_CHAR16)digits[--count];
    }
    wide[idx] = 0;
    system_table->console_out->output_string(system_table->console_out, wide);
}

static uint8_t mask_bits(uint32_t mask) {
    uint8_t bits = 0;
    while (mask) {
        bits = (uint8_t)(bits + (mask & 1U));
        mask >>= 1;
    }
    return bits;
}

static void report_framebuffer_missing(const char* reason) {
    print_ascii("NovaT UEFI loader: framebuffer unavailable (");
    print_ascii(reason);
    print_ascii(")\r\n");
}

/* Describe the current GOP mode in the boot contract. Leaves `available = 0`
 * when GOP is absent or the mode is not a plain linear framebuffer. */
static void fill_framebuffer_info(EFI_BOOT_SERVICES* bs, boot_fb_info_t* fb) {
    zero_bytes(fb, sizeof(*fb));
    EFI_GRAPHICS_OUTPUT_PROTOCOL* gop = 0;
    if (bs->locate_protocol(&graphics_output_guid, 0, (void**)&gop) != 0 || !gop) {
        report_framebuffer_missing("no GOP");
        return;
    }
    if (!gop->mode) {
        report_framebuffer_missing("no GOP mode");
        return;
    }

    /* QueryMode is authoritative for the current mode; reading Mode->Info
     * directly is not portable across firmware builds. */
    EFI_GRAPHICS_OUTPUT_MODE_INFORMATION* info = 0;
    uint64_t info_size = 0;
    EFI_STATUS query_status = ((EFI_GOP_QUERY_MODE)gop->query_mode)(
        gop, gop->mode->mode, &info_size, &info);
    if (query_status != 0 || !info || info_size < sizeof(*info)) {
        report_framebuffer_missing("GOP query failed");
        return;
    }

    if (info->horizontal_resolution == 0 ||
        info->vertical_resolution == 0 ||
        info->horizontal_resolution > BOOT_FB_MAX_DIMENSION ||
        info->vertical_resolution > BOOT_FB_MAX_DIMENSION ||
        info->pixels_per_scan_line < info->horizontal_resolution) {
        report_framebuffer_missing("unsupported resolution");
        return;
    }

    uint32_t bpp = 0;
    switch (info->pixel_format) {
    case 0: /* PixelRedGreenBlueReserved8BitPerColor */
    case 1: /* PixelBlueGreenRedReserved8BitPerColor */
        bpp = 32;
        break;
    case 2: /* PixelBitMask */
        bpp = (uint32_t)mask_bits(info->pixel_information.red_mask) +
              mask_bits(info->pixel_information.green_mask) +
              mask_bits(info->pixel_information.blue_mask) +
              mask_bits(info->pixel_information.reserved_mask);
        break;
    default:
        report_framebuffer_missing("blt-only pixel format");
        return;
    }
    if (bpp != 15 && bpp != 16 && bpp != 24 && bpp != 32) {
        report_framebuffer_missing("unsupported pixel depth");
        return;
    }

    uint64_t pitch = (uint64_t)info->pixels_per_scan_line * ((bpp + 7U) / 8U);
    uint64_t fb_size = pitch * info->vertical_resolution;
    if (pitch > UINT32_MAX || gop->mode->frame_buffer_base == 0 ||
        gop->mode->frame_buffer_size < fb_size) {
        report_framebuffer_missing("GOP framebuffer range");
        return;
    }

    fb->base = gop->mode->frame_buffer_base;
    fb->width = info->horizontal_resolution;
    fb->height = info->vertical_resolution;
    fb->pitch = (uint32_t)pitch;
    fb->bpp = (uint8_t)bpp;
    fb->available = 1;

    print_ascii("NovaT UEFI loader: framebuffer ");
    print_number(fb->width);
    print_ascii("x");
    print_number(fb->height);
    print_ascii(" ");
    print_number(fb->bpp);
    print_ascii("bpp\r\n");
}

/* Require a usable region and map coverage for the kernel image, matching the
 * kernel's own validation. Returns 0 when the map is safe to hand off. */
static int memory_map_problem(const boot_memory_region_t* regions,
                              uint32_t region_count) {
    int covered = 0;
    int usable = 0;
    for (uint32_t i = 0; i < region_count; ++i) {
        const boot_memory_region_t* region = &regions[i];
        uint64_t end;
        if (!(region->attributes & 1U)) continue;
        end = region->base + region->length;
        if (region->type == BOOT_MEMORY_USABLE) usable = 1;
        if (region->base <= UEFI_KERNEL_START && end >= KERNEL_MEMORY_END) {
            covered = 1;
        }
    }
    if (!usable) return -1;
    if (!covered) return -2;
    return 0;
}

static uint64_t setup_page_tables(EFI_BOOT_SERVICES* bs) {
    void* tables = 0;
    if (!allocate_pages(bs, EFI_ALLOCATE_MAX_ADDRESS, UEFI_MAX_ADDRESS,
                        UEFI_PAGE_TABLE_COUNT, &tables)) return 0;
    zero_bytes(tables, UEFI_PAGE_TABLE_COUNT * EFI_PAGE_SIZE);

    uint64_t* pml4 = tables;
    uint64_t* pdpt = pml4 + 512;
    uint64_t* pd = pdpt + 512;
    pml4[0] = (uint64_t)(uintptr_t)pdpt | 3;
    pml4[256] = (uint64_t)(uintptr_t)pdpt | 3;
    for (uint32_t i = 0; i < 4; ++i) {
        pdpt[i] = (uint64_t)(uintptr_t)(pd + i * 512) | 3;
        for (uint32_t j = 0; j < 512; ++j) {
            pd[i * 512 + j] =
                ((uint64_t)i * 512 + j) * 0x200000ULL | 0x83;
        }
    }
    return (uint64_t)(uintptr_t)pml4;
}

static void EFIAPI transition_template(uint64_t, uint64_t, uint64_t, uint64_t)
    __attribute__((noreturn, naked, used, noinline));
static void EFIAPI transition_template(uint64_t, uint64_t, uint64_t, uint64_t) {
    __asm__ __volatile__(
        ".global uefi_transition_start\n"
        "uefi_transition_start:\n"
        "cli\n"
        "mov %rcx, %rax\n"
        "mov %rdx, %rdi\n"
        "mov %r9, %rsp\n"
        "and $-16, %rsp\n"
        "mov %r8, %cr3\n"
        "xor %rbp, %rbp\n"
        "jmp *%rax\n"
        ".global uefi_transition_end\n"
        "uefi_transition_end:\n");
}
extern uint8_t uefi_transition_start[];
extern uint8_t uefi_transition_end[];

EFI_STATUS EFIAPI efi_main(EFI_HANDLE image_handle,
                           EFI_SYSTEM_TABLE* st) {
    system_table = st;
    EFI_BOOT_SERVICES* bs = st->boot_services;
    void* root_interface = 0;
    EFI_FILE_PROTOCOL* kernel_file = 0;
    if (!read_kernel(bs, image_handle, &root_interface, &kernel_file)) {
        return fail("cannot open \\kernel.bin", 1);
    }

    uint64_t info_size = 0;
    EFI_STATUS status = kernel_file->get_info(
        kernel_file, &file_info_guid, &info_size, 0);
    if (status != EFI_BUFFER_TOO_SMALL || info_size < sizeof(EFI_FILE_INFO)) {
        return fail("cannot read kernel file information", status);
    }
    EFI_FILE_INFO* file_info = 0;
    status = bs->allocate_pool(EFI_LOADER_DATA, info_size, (void**)&file_info);
    if (status != 0) return fail("cannot allocate file information", status);
    status = kernel_file->get_info(
        kernel_file, &file_info_guid, &info_size, file_info);
    if (status != 0 || file_info->file_size != KERNEL_IMAGE_SIZE) {
        bs->free_pool(file_info);
        return fail("kernel file size does not match the built kernel", status);
    }
    bs->free_pool(file_info);

    uint64_t kernel_bytes = KERNEL_IMAGE_SIZE;
    uint64_t kernel_pages =
        (KERNEL_MEMORY_END - UEFI_KERNEL_START + EFI_PAGE_SIZE - 1) /
        EFI_PAGE_SIZE;
    void* kernel = 0;
    if (KERNEL_MEMORY_END <= UEFI_KERNEL_START ||
        KERNEL_MEMORY_END > 0x100000000ULL ||
        !allocate_pages(bs, EFI_ALLOCATE_ADDRESS, UEFI_KERNEL_START,
                        kernel_pages, &kernel)) {
        return fail("cannot reserve the kernel load range", 1);
    }
    status = kernel_file->read(kernel_file, &kernel_bytes, kernel);
    kernel_file->close(kernel_file);
    if (status != 0 || kernel_bytes != KERNEL_IMAGE_SIZE) {
        return fail("kernel read failed or was short", status);
    }

    const uint32_t* kernel_header = kernel;
    if (kernel_header[0] != BOOT_PARAMS_MAGIC || kernel_header[1] != 1) {
        return fail("kernel signature is invalid", 1);
    }

    /* Authenticate the kernel image before it can run. A missing, malformed, or
     * mismatched signature is fatal: the loader never hands off an unverified
     * image on the UEFI path. */
    void* signature_blob = 0;
    if (!read_signature_blob(bs, (EFI_FILE_PROTOCOL*)root_interface,
                             &signature_blob)) {
        ((EFI_FILE_PROTOCOL*)root_interface)->close(
            (EFI_FILE_PROTOCOL*)root_interface);
        return fail("kernel signature is missing or unreadable", 1);
    }
    ((EFI_FILE_PROTOCOL*)root_interface)->close(
        (EFI_FILE_PROTOCOL*)root_interface);
    if (!verify_kernel_signature(kernel, KERNEL_IMAGE_SIZE, signature_blob)) {
        return fail("kernel signature verification failed", 1);
    }
    print_ascii("NovaT UEFI loader: kernel signature verified\r\n");

    uint64_t tcg2_log_address = 0;
    uint32_t tcg2_log_size = 0;
    if (!prepare_tcg2_handoff(bs, kernel, KERNEL_IMAGE_SIZE,
                              &tcg2_log_address, &tcg2_log_size)) {
        return 1;
    }

    uint64_t page_table = setup_page_tables(bs);
    if (!page_table) return fail("cannot allocate page tables", 1);
    void* parameters_pages = 0;
    if (!allocate_pages(bs, EFI_ALLOCATE_MAX_ADDRESS, UEFI_MAX_ADDRESS, 3,
                        &parameters_pages)) {
        return fail("cannot allocate boot parameters", 1);
    }
    zero_bytes(parameters_pages, 3ULL * EFI_PAGE_SIZE);
    void* stack = 0;
    if (!allocate_pages(bs, EFI_ALLOCATE_MAX_ADDRESS, UEFI_MAX_ADDRESS,
                        UEFI_STACK_PAGES, &stack)) {
        return fail("cannot allocate kernel stack", 1);
    }
    void* transition = 0;
    if (!allocate_pages(bs, EFI_ALLOCATE_MAX_ADDRESS, UEFI_MAX_ADDRESS, 1,
                        &transition)) {
        return fail("cannot allocate transition page", 1);
    }
    uint64_t transition_size =
        (uint64_t)(uefi_transition_end - uefi_transition_start);
    if (transition_size > EFI_PAGE_SIZE) {
        return fail("kernel transition code exceeds one page", 1);
    }
    for (uint64_t i = 0; i < transition_size; ++i) {
        ((uint8_t*)transition)[i] = uefi_transition_start[i];
    }
    void* raw_map = 0;
    uint64_t raw_map_size = 0;
    uint64_t map_key = 0;
    uint64_t descriptor_size = 0;
    uint32_t descriptor_version = 0;
    status = bs->get_memory_map(&raw_map_size, 0, &map_key,
                                &descriptor_size, &descriptor_version);
    if (status != EFI_BUFFER_TOO_SMALL || descriptor_size == 0) {
        return fail("cannot query the firmware memory map", status);
    }
    raw_map_size += descriptor_size * 32ULL;
    status = bs->allocate_pool(EFI_LOADER_DATA, raw_map_size, &raw_map);
    if (status != 0) return fail("cannot allocate firmware map buffer", status);

    boot_params_t* parameters = parameters_pages;
    boot_memory_region_t* regions =
        (boot_memory_region_t*)((uint8_t*)parameters_pages + EFI_PAGE_SIZE);
    parameters->magic = BOOT_PARAMS_MAGIC;
    parameters->version = BOOT_PARAMS_VERSION;
    parameters->size = sizeof(*parameters);
    parameters->memory_map = (uint64_t)(uintptr_t)regions;
    parameters->memory_map_entry_size = sizeof(*regions);
    parameters->kernel_phys_start = UEFI_KERNEL_START;
    parameters->kernel_image_size = KERNEL_IMAGE_SIZE;
    parameters->kernel_sector_count =
        (uint32_t)((KERNEL_IMAGE_SIZE + 511ULL) / 512ULL);
    parameters->boot_drive = UINT32_MAX;
    parameters->kernel_memory_end = KERNEL_MEMORY_END;
    parameters->kernel_entry = KERNEL_ENTRY;
    parameters->boot_source = BOOT_SOURCE_UEFI;
    parameters->acpi_rsdp = find_acpi_rsdp(st);
    /* The loader verified this blob against the trusted key before it left boot
     * services; the kernel re-validates the record's bounds. */
    parameters->signature.present = 1;
    parameters->signature.algorithm = BOOT_SIG_ALG_RSA2048_SHA256;
    parameters->signature.image_base = UEFI_KERNEL_START;
    parameters->signature.image_size = KERNEL_IMAGE_SIZE;
    parameters->signature.signature = (uint64_t)(uintptr_t)signature_blob;
    parameters->signature.signature_size = BOOT_SIG_BLOB_SIZE;
    parameters->signature.reserved = 0;
    parameters->tcg2_event_log = tcg2_log_address;
    parameters->tcg2_event_log_size = tcg2_log_size;
    parameters->tcg2_event_log_format =
        tcg2_log_size ? BOOT_EVENTLOG_FORMAT_TCG2_SHA256
                      : BOOT_EVENTLOG_FORMAT_NONE;
    fill_framebuffer_info(bs, &parameters->fb);

    print_ascii("NovaT UEFI loader: exiting boot services\r\n");
    for (uint32_t attempt = 0; attempt < 4; ++attempt) {
        uint64_t current_map_size = raw_map_size;
        status = bs->get_memory_map(&current_map_size, raw_map, &map_key,
                                    &descriptor_size, &descriptor_version);
        if (status != 0) break;
        uint32_t region_count = 0;
        uint64_t effective_descriptor_size = descriptor_size;
#if UEFI_TEST_MAP_FAULT == 1
        /* Not a divisor of the map size: map normalization must reject it. */
        effective_descriptor_size += 1;
#endif
        if (!normalize_memory_map(raw_map, current_map_size,
                                  effective_descriptor_size, regions,
                                  &region_count)) {
            return fail("firmware memory map is malformed", 1);
        }
#if UEFI_TEST_MAP_FAULT == 2
        for (uint32_t i = 0; i < region_count; ++i) {
            uint64_t end = regions[i].base + regions[i].length;
            if (regions[i].base <= UEFI_KERNEL_START && end >= KERNEL_MEMORY_END) {
                regions[i].base = 0x80000000ULL;
                regions[i].length = 0x1000ULL;
            }
        }
#endif
        int map_problem = memory_map_problem(regions, region_count);
        if (map_problem != 0) {
            return fail(map_problem == -1
                            ? "firmware memory map has no usable memory"
                            : "kernel range is not covered by the memory map",
                        1);
        }
        parameters->memory_map_count = region_count;
        uint64_t exit_key = map_key;
#if UEFI_TEST_STALE_KEY
        if (attempt == 0) exit_key ^= 1U;
#endif
#if UEFI_TEST_MAP_FAULT == 3
        /* Mutate the firmware memory map between GetMemoryMap and
         * ExitBootServices: the pool allocation splits a free descriptor, so
         * the map key we hold is stale and the first exit must be retried. */
        if (attempt == 0) {
            void* churn = 0;
            status = bs->allocate_pool(EFI_LOADER_DATA, EFI_PAGE_SIZE, &churn);
            if (status != 0) return fail("cannot allocate map-mutation buffer", status);
            print_ascii("NovaT UEFI loader: memory map mutated before ExitBootServices\r\n");
        }
#endif
        status = bs->exit_boot_services(image_handle, exit_key);
        if (status == 0) {
            ((void (EFIAPI *)(uint64_t, uint64_t, uint64_t, uint64_t))
                 (uintptr_t)transition)(
                KERNEL_ENTRY, (uint64_t)(uintptr_t)parameters, page_table,
                (uint64_t)(uintptr_t)stack + UEFI_STACK_PAGES * EFI_PAGE_SIZE);
        }
    }
    return fail("ExitBootServices or memory-map validation failed", status);
}
