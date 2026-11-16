#include <drivers/acpi.h>
#include <drivers/pci.h>
#include <drivers/serial.h>
#include <mm/heap.h>
#include <stddef.h>
#include <debug.h>

static rsdp_v2_t* rsdp = NULL;
static int acpi_available = 0;

/* MADT discovery state (populated by acpi_parse_madt_entries) */
static uint32_t madt_local_apic_address = 0;
static uint32_t madt_ioapic_address = 0;

int acpi_init(void) {
    rsdp = acpi_find_rsdp();
    if (!rsdp) {
        debug_print("ACPI: No RSDP found\n");
        return ACPI_NOT_FOUND;
    }
    acpi_available = 1;
    debug_print("ACPI: Initialized (RSDP revision %d)\n", rsdp->revision);

    madt_t* madt = acpi_parse_madt();
    if (madt) {
        acpi_parse_madt_entries(madt);
    } else {
        debug_print("ACPI: No MADT found\n");
    }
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
    return acpi_find_table("APIC");
}

/* Print a fixed-length (non-null-terminated) ACPI signature field to serial. */
static void acpi_print_fixed(const char* s, int n) {
    char buf[9];
    int i;
    if (n < 0) {
        n = 0;
    }
    if (n > 8) {
        n = 8;
    }
    for (i = 0; i < n; i++) {
        buf[i] = s[i];
    }
    buf[n] = '\0';
    serial_puts(buf);
}

uint32_t acpi_get_local_apic_address(void) {
    return madt_local_apic_address;
}

uint32_t acpi_get_ioapic_address(void) {
    return madt_ioapic_address;
}

/*
 * Walk the MADT table, validate entry bounds, and discover the local APIC
 * address, the IOAPIC address, the CPU count and the ISA / I/O APIC interrupt
 * sources.  All entry reads are bounds-checked against the MADT header length
 * so we never read past the end of the table.
 */
int acpi_parse_madt_entries(madt_t* madt) {
    const uint8_t* end;
    const uint8_t* ptr;
    madt_entry_header_t entry;
    int local_apics = 0;
    int ioapics = 0;
    int isr_sources = 0;
    int nmi_sources = 0;

    if (!madt) {
        serial_puts("ACPI: MADT table not found\n");
        return ACPI_ERROR;
    }

    /* Bounds check: the table must be large enough to hold the fixed header. */
    if (madt->header.length < sizeof(madt_t)) {
        serial_puts("ACPI: MADT length smaller than header\n");
        return ACPI_ERROR;
    }

    madt_local_apic_address = madt->local_apic_address;
    madt_ioapic_address = 0;

    end = (const uint8_t*)madt + madt->header.length;
    ptr = (const uint8_t*)madt + sizeof(madt_t);

    serial_puts("ACPI: MADT local_apic_address=");
    serial_printf("%x", (uint64_t)madt->local_apic_address);
    serial_puts(" flags=");
    serial_printf("%x", (uint64_t)madt->flags);
    serial_puts("\n");

    while (ptr + sizeof(madt_entry_header_t) <= end) {
        __builtin_memcpy(&entry, ptr, sizeof(entry));
        uint32_t elen = entry.length;

        /* A zero-length entry would loop forever; reject it. */
        if (elen < sizeof(madt_entry_header_t)) {
            serial_puts("ACPI: MADT entry with invalid length\n");
            break;
        }

        /* Bounds check: the entry must not extend past the table end. */
        if (ptr + elen > end) {
            serial_puts("ACPI: MADT entry extends past table end\n");
            break;
        }

        switch (entry.type) {
            case MADT_TYPE_LOCAL_APIC: {
                madt_local_apic_t lapic;
                if (elen >= sizeof(madt_local_apic_t)) {
                    __builtin_memcpy(&lapic, ptr, sizeof(lapic));
                    local_apics++;
                    serial_puts("ACPI:   local APIC processor_id=");
                    serial_printf("%u", (unsigned)lapic.processor_id);
                    serial_puts(" apic_id=");
                    serial_printf("%u", (unsigned)lapic.apic_id);
                    serial_puts(" flags=");
                    serial_printf("%x", (uint64_t)lapic.flags);
                    serial_puts("\n");
                } else {
                    serial_puts("ACPI:   local APIC entry too small\n");
                }
                break;
            }
            case MADT_TYPE_IOAPIC: {
                madt_ioapic_t ioapic;
                if (elen >= sizeof(madt_ioapic_t)) {
                    __builtin_memcpy(&ioapic, ptr, sizeof(ioapic));
                    madt_ioapic_address = ioapic.ioapic_address;
                    ioapics++;
                    serial_puts("ACPI:   IOAPIC id=");
                    serial_printf("%u", (unsigned)ioapic.ioapic_id);
                    serial_puts(" address=");
                    serial_printf("%x", (uint64_t)ioapic.ioapic_address);
                    serial_puts(" gsi_base=");
                    serial_printf("%x", (uint64_t)ioapic.global_system_interrupt_base);
                    serial_puts("\n");
                } else {
                    serial_puts("ACPI:   IOAPIC entry too small\n");
                }
                break;
            }
            case MADT_TYPE_INTERRUPT_SOURCE: {
                madt_interrupt_source_t isrc;
                if (elen >= sizeof(madt_interrupt_source_t)) {
                    __builtin_memcpy(&isrc, ptr, sizeof(isrc));
                    isr_sources++;
                    serial_puts("ACPI:   interrupt source bus=");
                    serial_printf("%u", (unsigned)isrc.bus);
                    serial_puts(" source_irq=");
                    serial_printf("%u", (unsigned)isrc.source);
                    serial_puts(" gsi=");
                    serial_printf("%x", (uint64_t)isrc.global_system_interrupt);
                    serial_puts(" flags=");
                    serial_printf("%x", (uint64_t)isrc.flags);
                    serial_puts("\n");
                } else {
                    serial_puts("ACPI:   interrupt source entry too small\n");
                }
                break;
            }
            case MADT_TYPE_NMI_SOURCE: {
                madt_nmi_source_t nmi;
                if (elen >= sizeof(madt_nmi_source_t)) {
                    __builtin_memcpy(&nmi, ptr, sizeof(nmi));
                    nmi_sources++;
                    serial_puts("ACPI:   NMI source gsi=");
                    serial_printf("%x", (uint64_t)nmi.global_system_interrupt);
                    serial_puts(" flags=");
                    serial_printf("%x", (uint64_t)nmi.flags);
                    serial_puts("\n");
                } else {
                    serial_puts("ACPI:   NMI source entry too small\n");
                }
                break;
            }
            default:
                serial_puts("ACPI:   unknown MADT entry type=");
                serial_printf("%u", (unsigned)entry.type);
                serial_puts(" length=");
                serial_printf("%u", (unsigned)entry.length);
                serial_puts("\n");
                break;
        }

        ptr += entry.length;
    }

    serial_puts("ACPI: MADT summary: local_apics=");
    serial_printf("%d", local_apics);
    serial_puts(" ioapics=");
    serial_printf("%d", ioapics);
    serial_puts(" isr_sources=");
    serial_printf("%d", isr_sources);
    serial_puts(" nmi_sources=");
    serial_printf("%d", nmi_sources);
    serial_puts("\n");

    return local_apics;
}

/*
 * Print RSDP, FADT and MADT table information to serial with bounds checking.
 * The real ACPI table header is used for signature/length validation.
 */
void acpi_print_table_info(void) {
    acpi_table_header_t* hdr;
    fadt_t* fadt;
    madt_t* madt;

    if (!rsdp || !acpi_available) {
        serial_puts("ACPI: RSDP not available\n");
        return;
    }

    serial_puts("ACPI: Table info:\n");
    serial_puts("ACPI:   RSDP: ");
    acpi_print_fixed(rsdp->signature, 6);
    serial_printf(" revision=%u length=%u rsdt=");
    serial_printf("%x", (uint64_t)rsdp->rsdt_address);
    serial_puts(" xsdt=");
    serial_printf("%lx", rsdp->xsdt_address);
    serial_puts("\n");
    serial_puts("ACPI:     OEM ID: ");
    acpi_print_fixed(rsdp->oem_id, ACPI_OEM_ID_LEN);
    serial_puts("\n");

    /* FADT: use the real table header for bounds/signature checking. */
    fadt = acpi_find_table("FACP");
    if (fadt) {
        hdr = (acpi_table_header_t*)fadt;
        if (hdr->length < sizeof(acpi_table_header_t)) {
            serial_puts("ACPI:   FADT: length too small\n");
        } else {
            serial_puts("ACPI:   FADT: ");
            acpi_print_fixed(hdr->signature, 4);
            serial_printf(" length=%u revision=%u\n",
                hdr->length, (unsigned)hdr->revision);
            serial_puts("ACPI:     OEM ID: ");
            acpi_print_fixed(hdr->oem_id, 6);
            serial_puts("\n");
        }
    } else {
        serial_puts("ACPI:   FADT: not found\n");
    }

    /* MADT. */
    madt = acpi_parse_madt();
    if (madt) {
        if (madt->header.length < sizeof(madt_t)) {
            serial_puts("ACPI:   MADT: length too small\n");
        } else {
            serial_puts("ACPI:   MADT: ");
            acpi_print_fixed(madt->header.signature, 4);
            serial_printf(" length=%u revision=%u local_apic_address=");
            serial_printf("%x", (uint64_t)madt->local_apic_address);
            serial_puts(" flags=");
            serial_printf("%x", (uint64_t)madt->flags);
            serial_puts("\n");
            serial_puts("ACPI:     OEM ID: ");
            acpi_print_fixed(madt->header.oem_id, 6);
            serial_puts("\n");
        }
    } else {
        serial_puts("ACPI:   MADT: not found\n");
    }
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
