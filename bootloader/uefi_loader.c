#include <stdint.h>
#include "kernel/boot/boot_contract.h"

#define EFIAPI __attribute__((ms_abi))
#define EFI_ERROR_BIT (1ULL << 63)
#define EFI_BUFFER_TOO_SMALL (EFI_ERROR_BIT | 5U)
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
    ((EFI_FILE_PROTOCOL*)root_interface)->close(
        (EFI_FILE_PROTOCOL*)root_interface);
    if (status != 0 || kernel_bytes != KERNEL_IMAGE_SIZE) {
        return fail("kernel read failed or was short", status);
    }

    const uint32_t* signature = kernel;
    if (signature[0] != BOOT_PARAMS_MAGIC || signature[1] != 1) {
        return fail("kernel signature is invalid", 1);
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
    parameters->reserved = 0;
    /* `signature` and `tcg2_event_log` stay zeroed: signing arrives with T0 and
     * the event log with T2. GOP data is captured before boot services exit. */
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
