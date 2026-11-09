#include <drivers/acpi.h>
#include <drivers/pci.h>
#include <mm/heap.h>
#include <stddef.h>
#include <debug.h>

static rsdp_v2_t* rsdp = NULL;
static int acpi_available = 0;

int acpi_init(void) {
    rsdp = acpi_find_rsdp();
    if (!rsdp) {
        debug_print("ACPI: No RSDP found\n");
        return ACPI_NOT_FOUND;
    }
    acpi_available = 1;
    debug_print("ACPI: Initialized (RSDP revision %d)\n", rsdp->revision);
    return ACPI_SUCCESS;
}

rsdp_v2_t* acpi_find_rsdp(void) {
    uint16_t ebda_seg;
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Warray-bounds=0"
#pragma GCC diagnostic ignored "-Wstringop-overread"
    __builtin_memcpy(&ebda_seg, (const void*)0x40E, sizeof(ebda_seg));
#pragma GCC diagnostic pop
    if (ebda_seg) {
        uint64_t* ebda = (uint64_t*)(uintptr_t)(ebda_seg << 4);
        for (uint64_t* p = ebda; p < (uint64_t*)((uintptr_t)ebda + 0x400); p += 1) {
            rsdp_v2_t* rsdp = (rsdp_v2_t*)p;
            if (rsdp->signature[0] == 'R' && rsdp->signature[1] == 'S' &&
                rsdp->signature[2] == 'D' && rsdp->signature[3] == ' ') {
                uint8_t sum = 0;
                for (uint32_t i = 0; i < rsdp->length; i++) {
                    sum += ((uint8_t*)rsdp)[i];
                }
                if (sum == 0) {
                    return rsdp;
                }
            }
        }
    }
    return NULL;
}

void* acpi_find_table(const char* signature) {
    if (!rsdp || !acpi_available) return NULL;
    uint64_t xsdt_addr = rsdp->xsdt_address;
    if (xsdt_addr == 0) {
        xsdt_addr = rsdp->rsdt_address;
    }
    xsdt_entry_t* entries = (xsdt_entry_t*)xsdt_addr;
    int count = (xsdt_addr == rsdp->rsdt_address) ?
        (rsdp->length - sizeof(rsdp_v1_t)) / sizeof(rsdt_entry_t) :
        (rsdp->length - sizeof(rsdp_v2_t)) / sizeof(xsdt_entry_t);
    for (int i = 0; i < count; i++) {
        acpi_table_header_t* hdr = (acpi_table_header_t*)entries[i].address;
        if (hdr->signature[0] == signature[0] && hdr->signature[1] == signature[1] &&
            hdr->signature[2] == signature[2] && hdr->signature[3] == signature[3]) {
            return hdr;
        }
    }
    return NULL;
}

fadt_t* acpi_parse_fadt(void) {
    return (fadt_t*)acpi_find_table("FACP");
}

madt_t* acpi_parse_madt(void) {
    return (madt_t*)acpi_find_table("APIC");
}

int acpi_parse_prt(acpi_irq_entry_t* entries, int max_entries) {
    (void)entries; (void)max_entries;
    int count = 0;
    return count;
}

int acpi_enumerate_pci(acpi_pci_device_t* devices, int max_devices) {
    (void)devices; (void)max_devices;
    return 0;
}

int acpi_get_irq(acpi_pci_device_t* dev) {
    (void)dev;
    return -1;
}

int acpi_eval_method(const char* path, const char* method) {
    (void)path; (void)method;
    return ACPI_NOT_FOUND;
}

void acpi_shutdown(void) {
}

fadt_t* acpi_get_fadt(void) {
    return acpi_parse_fadt();
}

int acpi_is_available(void) {
    return acpi_available;
}
