#include <drivers/acpi.h>
#include <drivers/serial.h>
#include <arch/x86_64/cpuid.h>
#include <stddef.h>
#include <stdint.h>

static rsdp_v2_t* rsdp = NULL;
static int acpi_available = 0;

/* MADT discovery state (populated by acpi_parse_madt_entries) */
static uint32_t madt_local_apic_address = 0;
static uint32_t madt_ioapic_address = 0;
static uint32_t madt_ioapic_gsi_base = 0;
static acpi_irq_override_t irq_overrides[ACPI_MAX_IRQ_OVERRIDES];
static int irq_override_count = 0;

/* TPM2 / HPET discovery state. */
static acpi_tpm2_info_t tpm2_info;
static uint64_t hpet_address = 0;

static uint8_t acpi_checksum(const void* data, uint32_t length) {
    const uint8_t* bytes = (const uint8_t*)data;
    uint8_t sum = 0;
    for (uint32_t i = 0; i < length; i++) {
        sum = (uint8_t)(sum + bytes[i]);
    }
    return sum;
}

static void acpi_reset_state(void) {
    rsdp = NULL;
    acpi_available = 0;
    madt_local_apic_address = 0;
    madt_ioapic_address = 0;
    madt_ioapic_gsi_base = 0;
    irq_override_count = 0;
    for (uint32_t i = 0; i < ACPI_MAX_IRQ_OVERRIDES; i++) {
        irq_overrides[i].bus = 0;
        irq_overrides[i].source = 0;
        irq_overrides[i].gsi = 0;
        irq_overrides[i].flags = 0;
    }
    tpm2_info.present = 0;
    tpm2_info.platform_class = 0;
    tpm2_info.control_area = 0;
    tpm2_info.start_method = 0;
    hpet_address = 0;
}

static int acpi_signature_is(const char* signature, const char* expected) {
    for (int i = 0; i < 4; i++) {
        if (signature[i] != expected[i]) {
            return 0;
        }
    }
    return 1;
}

static void acpi_print_signature(const char* signature) {
    char buf[5];
    for (int i = 0; i < 4; i++) {
        buf[i] = (signature[i] >= 0x20 && signature[i] < 0x7F) ? signature[i] : '?';
    }
    buf[4] = '\0';
    serial_puts(buf);
}

int acpi_validate_rsdp(const rsdp_v2_t* candidate, uint32_t available,
                       const char** reason) {
    static const char* unused = "";
    if (!reason) {
        reason = &unused;
    }
    *reason = "";

    if (!candidate) {
        *reason = "null RSDP";
        return ACPI_ERROR;
    }

    for (int i = 0; i < 8; i++) {
        if (candidate->signature[i] != ACPI_SIGNATURE_RSDP[i]) {
            *reason = "signature mismatch";
            return ACPI_ERROR;
        }
    }

    if (available != 0 && available < sizeof(rsdp_v1_t)) {
        *reason = "truncated v1 RSDP";
        return ACPI_ERROR;
    }

    /* Revision 0 defines only the 20-byte v1 structure. */
    if (acpi_checksum(candidate, sizeof(rsdp_v1_t)) != 0) {
        *reason = "v1 checksum mismatch";
        return ACPI_ERROR;
    }

    if (candidate->revision >= ACPI_RSDP_REVISION_2) {
        if (available != 0 && available < sizeof(rsdp_v2_t)) {
            *reason = "truncated v2 RSDP";
            return ACPI_ERROR;
        }
        if (candidate->length < sizeof(rsdp_v2_t)) {
            *reason = "v2 RSDP length too small";
            return ACPI_ERROR;
        }
        if (candidate->length > ACPI_RSDP_MAX_LENGTH) {
            *reason = "v2 RSDP length exceeds limit";
            return ACPI_ERROR;
        }
        if (available != 0 && candidate->length > available) {
            *reason = "v2 RSDP length exceeds available bytes";
            return ACPI_ERROR;
        }
        if (acpi_checksum(candidate, candidate->length) != 0) {
            *reason = "extended checksum mismatch";
            return ACPI_ERROR;
        }
    }

    return ACPI_SUCCESS;
}

static int acpi_validate_table_at(const void* address, uint32_t available,
                                  const char** reason) {
    static const char* unused = "";
    if (!reason) {
        reason = &unused;
    }
    *reason = "";

    if (!address) {
        *reason = "null table";
        return ACPI_ERROR;
    }
    if (available != 0 && available < sizeof(acpi_table_header_t)) {
        *reason = "truncated table header";
        return ACPI_ERROR;
    }

    /* Byte-copy the header so this also works for packed/unaligned table
     * pointers while the checksum still covers the real table body. */
    acpi_table_header_t header;
    __builtin_memcpy(&header, address, sizeof(header));

    if (header.length < sizeof(acpi_table_header_t)) {
        *reason = "length smaller than the table header";
        return ACPI_ERROR;
    }
    if (header.length > ACPI_TABLE_MAX_LENGTH) {
        *reason = "length exceeds the ACPI sanity limit";
        return ACPI_ERROR;
    }
    if (available != 0 && header.length > available) {
        *reason = "length exceeds the available table bytes";
        return ACPI_ERROR;
    }
    if (acpi_checksum(address, header.length) != 0) {
        *reason = "checksum mismatch";
        return ACPI_ERROR;
    }

    return ACPI_SUCCESS;
}

int acpi_validate_table_header(const acpi_table_header_t* header,
                               uint32_t available, const char** reason) {
    return acpi_validate_table_at(header, available, reason);
}

/* Scan a 16-byte-aligned address range for an RSDP. Malformed candidates are
 * reported and skipped so one damaged copy cannot hide a valid one. */
static rsdp_v2_t* acpi_scan_rsdp_region(uint64_t start, uint64_t end,
                                        const char* source) {
    for (uint64_t address = start; address + sizeof(rsdp_v1_t) <= end;
         address += 16) {
        rsdp_v2_t* candidate = (rsdp_v2_t*)(uintptr_t)address;
        int signature_match = 1;
        for (int i = 0; i < 8; i++) {
            if (candidate->signature[i] != ACPI_SIGNATURE_RSDP[i]) {
                signature_match = 0;
                break;
            }
        }
        if (!signature_match) {
            continue;
        }

        const char* reason = "";
        if (acpi_validate_rsdp(candidate, (uint32_t)(end - address), &reason) ==
            ACPI_SUCCESS) {
            serial_printf("ACPI: RSDP found in %s at %lx revision=%u\n",
                          source, address, (unsigned)candidate->revision);
            return candidate;
        }
        serial_printf("ACPI: REJECT RSDP in %s at %lx: %s\n",
                      source, address, reason);
    }
    return NULL;
}

rsdp_v2_t* acpi_find_rsdp(void) {
    uint16_t ebda_seg = 0;
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Warray-bounds=0"
#pragma GCC diagnostic ignored "-Wstringop-overread"
    __builtin_memcpy(&ebda_seg, (const void*)0x40E, sizeof(ebda_seg));
#pragma GCC diagnostic pop

    if (ebda_seg >= 0x8000) {
        uint64_t ebda = (uint64_t)ebda_seg << 4;
        uint64_t ebda_end = ebda + 1024;
        if (ebda < 0xA0000) {
            if (ebda_end > 0xA0000) {
                ebda_end = 0xA0000;
            }
            rsdp_v2_t* found = acpi_scan_rsdp_region(ebda, ebda_end, "EBDA");
            if (found) {
                return found;
            }
        }
    }

    return acpi_scan_rsdp_region(0xE0000, 0x100000, "BIOS ROM");
}

void* acpi_find_table(const char* signature) {
    if (!rsdp || !acpi_available) {
        return NULL;
    }

    uint64_t root_address = 0;
    int use_xsdt = 0;
    if (rsdp->revision >= ACPI_RSDP_REVISION_2 && rsdp->xsdt_address != 0) {
        root_address = rsdp->xsdt_address;
        use_xsdt = 1;
    } else if (rsdp->rsdt_address != 0) {
        root_address = rsdp->rsdt_address;
    } else {
        serial_puts("ACPI: REJECT RSDP: no RSDT or XSDT address\n");
        return NULL;
    }

    acpi_table_header_t* root = (acpi_table_header_t*)(uintptr_t)root_address;
    const char* reason = "";
    if (acpi_validate_table_header(root, 0, &reason) != ACPI_SUCCESS) {
        serial_printf("ACPI: REJECT root table at %lx: %s\n",
                      root_address, reason);
        return NULL;
    }

    const char* expected_root = use_xsdt ? ACPI_SIGNATURE_XSDT
                                         : ACPI_SIGNATURE_RSDT;
    if (!acpi_signature_is(root->signature, expected_root)) {
        serial_puts("ACPI: REJECT root table: unexpected signature ");
        acpi_print_signature(root->signature);
        serial_puts("\n");
        return NULL;
    }

    uint32_t entry_size = use_xsdt ? sizeof(xsdt_entry_t)
                                   : sizeof(rsdt_entry_t);
    uint32_t count = (root->length - sizeof(acpi_table_header_t)) / entry_size;
    const uint8_t* entries =
        (const uint8_t*)root + sizeof(acpi_table_header_t);

    for (uint32_t i = 0; i < count; i++) {
        uint64_t table_address = 0;
        if (use_xsdt) {
            xsdt_entry_t entry;
            __builtin_memcpy(&entry, entries + i * entry_size, sizeof(entry));
            table_address = entry.address;
        } else {
            rsdt_entry_t entry;
            __builtin_memcpy(&entry, entries + i * entry_size, sizeof(entry));
            table_address = entry.address;
        }
        if (table_address == 0) {
            continue;
        }

        acpi_table_header_t* header =
            (acpi_table_header_t*)(uintptr_t)table_address;
        if (acpi_validate_table_header(header, 0, &reason) != ACPI_SUCCESS) {
            serial_printf("ACPI: REJECT table at %lx: %s\n",
                          table_address, reason);
            continue;
        }
        if (acpi_signature_is(header->signature, signature)) {
            return header;
        }
    }

    return NULL;
}

fadt_t* acpi_parse_fadt(void) {
    return (fadt_t*)acpi_find_table(ACPI_SIGNATURE_FADT);
}

madt_t* acpi_parse_madt(void) {
    return acpi_find_table(ACPI_SIGNATURE_MADT);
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

uint32_t acpi_get_ioapic_gsi_base(void) {
    return madt_ioapic_gsi_base;
}

int acpi_get_irq_override_count(void) {
    return irq_override_count;
}

int acpi_get_irq_override(uint8_t isa_irq, uint32_t* gsi, uint16_t* flags) {
    for (int i = 0; i < irq_override_count; i++) {
        if (irq_overrides[i].bus == 0 && irq_overrides[i].source == isa_irq) {
            if (gsi) {
                *gsi = irq_overrides[i].gsi;
            }
            if (flags) {
                *flags = irq_overrides[i].flags;
            }
            return 0;
        }
    }
    return -1;
}

/*
 * Walk the MADT table, validate entry bounds, and discover the local APIC
 * address, the IOAPIC address, the CPU count and the ISA / I/O APIC interrupt
 * sources. All entry reads are bounds-checked against the MADT header length
 * so a malformed fixture cannot loop forever or read past the table.
 */
int acpi_parse_madt_entries(madt_t* madt) {
    const uint8_t* end;
    const uint8_t* ptr;
    madt_entry_header_t entry;
    int local_apics = 0;
    int ioapics = 0;
    int isr_sources = 0;
    int nmi_sources = 0;
    const char* reason = "";

    madt_local_apic_address = 0;
    madt_ioapic_address = 0;
    madt_ioapic_gsi_base = 0;
    irq_override_count = 0;

    if (!madt) {
        serial_puts("ACPI: MADT table not found\n");
        return ACPI_ERROR;
    }

    /* Validate the actual table, not a stack copy: the checksum covers the
     * entire table body, not just the 36-byte header. */
    if (acpi_validate_table_at(madt, 0, &reason) != ACPI_SUCCESS) {
        serial_printf("ACPI: REJECT MADT: %s\n", reason);
        return ACPI_ERROR;
    }

    /* Bounds check: the table must be large enough to hold the fixed header. */
    if (madt->header.length < sizeof(madt_t)) {
        serial_puts("ACPI: REJECT MADT: length smaller than the MADT header\n");
        return ACPI_ERROR;
    }

    madt_local_apic_address = madt->local_apic_address;
    end = (const uint8_t*)madt + madt->header.length;
    ptr = (const uint8_t*)madt + sizeof(madt_t);

    serial_printf("ACPI: MADT local_apic_address=%x flags=%x\n",
                  (unsigned)madt->local_apic_address,
                  (unsigned)madt->flags);

    while (ptr + sizeof(madt_entry_header_t) <= end) {
        __builtin_memcpy(&entry, ptr, sizeof(entry));
        uint32_t elen = entry.length;

        /* A zero-length entry would loop forever; reject it. */
        if (elen < sizeof(madt_entry_header_t)) {
            serial_puts("ACPI: REJECT MADT: entry with invalid length\n");
            return ACPI_ERROR;
        }

        /* Bounds check: the entry must not extend past the table end. */
        if (ptr + elen > end) {
            serial_puts("ACPI: REJECT MADT: entry extends past table end\n");
            return ACPI_ERROR;
        }

        switch (entry.type) {
            case MADT_TYPE_LOCAL_APIC: {
                madt_local_apic_t lapic;
                if (elen >= sizeof(madt_local_apic_t)) {
                    __builtin_memcpy(&lapic, ptr, sizeof(lapic));
                    local_apics++;
                    serial_printf("ACPI:   local APIC processor_id=%u apic_id=%u flags=%x\n",
                                  (unsigned)lapic.processor_id,
                                  (unsigned)lapic.apic_id,
                                  (unsigned)lapic.flags);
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
                    madt_ioapic_gsi_base = ioapic.global_system_interrupt_base;
                    ioapics++;
                    serial_printf("ACPI:   IOAPIC id=%u address=%x gsi_base=%x\n",
                                  (unsigned)ioapic.ioapic_id,
                                  (unsigned)ioapic.ioapic_address,
                                  (unsigned)ioapic.global_system_interrupt_base);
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
                    if (irq_override_count < (int)ACPI_MAX_IRQ_OVERRIDES) {
                        acpi_irq_override_t* override =
                            &irq_overrides[irq_override_count++];
                        override->bus = isrc.bus;
                        override->source = isrc.source;
                        override->gsi = isrc.global_system_interrupt;
                        override->flags = isrc.flags;
                    }
                    serial_printf("ACPI:   interrupt source bus=%u source_irq=%u gsi=%x flags=%x\n",
                                  (unsigned)isrc.bus,
                                  (unsigned)isrc.source,
                                  (unsigned)isrc.global_system_interrupt,
                                  (unsigned)isrc.flags);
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
                    serial_printf("ACPI:   NMI source gsi=%x flags=%x\n",
                                  (unsigned)nmi.global_system_interrupt,
                                  (unsigned)nmi.flags);
                } else {
                    serial_puts("ACPI:   NMI source entry too small\n");
                }
                break;
            }
            case MADT_TYPE_LOCAL_APIC_NMI: {
                madt_local_apic_nmi_t nmi;
                if (elen >= sizeof(madt_local_apic_nmi_t)) {
                    __builtin_memcpy(&nmi, ptr, sizeof(nmi));
                    serial_printf("ACPI:   local APIC NMI processor_id=%u flags=%x lint=%u\n",
                                  (unsigned)nmi.processor_id,
                                  (unsigned)nmi.flags,
                                  (unsigned)nmi.lint);
                } else {
                    serial_puts("ACPI:   local APIC NMI entry too small\n");
                }
                break;
            }
            case MADT_TYPE_LOCAL_APIC_ADDRESS_OVR: {
                madt_local_apic_address_override_t override;
                if (elen >= sizeof(madt_local_apic_address_override_t)) {
                    __builtin_memcpy(&override, ptr, sizeof(override));
                    madt_local_apic_address =
                        (uint32_t)override.local_apic_address;
                    serial_printf("ACPI:   local APIC address override=%lx\n",
                                  override.local_apic_address);
                } else {
                    serial_puts("ACPI:   local APIC address override entry too small\n");
                }
                break;
            }
            default:
                serial_printf("ACPI:   unknown MADT entry type=%u length=%u\n",
                              (unsigned)entry.type, (unsigned)entry.length);
                break;
        }

        ptr += elen;
    }

    serial_printf("ACPI: MADT summary: local_apics=%d ioapics=%d isr_sources=%d nmi_sources=%d\n",
                  local_apics, ioapics, isr_sources, nmi_sources);

    return local_apics;
}

int acpi_parse_tpm2(const acpi_table_header_t* table) {
    const char* reason = "";

    tpm2_info.present = 0;
    if (!table) {
        return ACPI_NOT_FOUND;
    }
    if (acpi_validate_table_header(table, 0, &reason) != ACPI_SUCCESS) {
        serial_printf("ACPI: REJECT TPM2: %s\n", reason);
        return ACPI_ERROR;
    }
    if (table->length < sizeof(tpm2_t)) {
        serial_puts("ACPI: REJECT TPM2: length smaller than the TPM2 table\n");
        return ACPI_ERROR;
    }

    tpm2_t tpm;
    __builtin_memcpy(&tpm, table, sizeof(tpm));
    tpm2_info.present = 1;
    tpm2_info.platform_class = tpm.platform_class;
    tpm2_info.control_area = tpm.control_area;
    tpm2_info.start_method = tpm.start_method;

    serial_printf("ACPI: TPM2 table platform_class=%u control_area=%lx start_method=%u\n",
                  (unsigned)tpm.platform_class, tpm.control_area,
                  (unsigned)tpm.start_method);
    return ACPI_SUCCESS;
}

int acpi_tpm2_present(void) {
    return tpm2_info.present;
}

int acpi_get_tpm2_info(acpi_tpm2_info_t* out) {
    if (!out) {
        return ACPI_ERROR;
    }
    *out = tpm2_info;
    return tpm2_info.present ? ACPI_SUCCESS : ACPI_NOT_FOUND;
}

int acpi_probe_hpet(void) {
    acpi_table_header_t* table = acpi_find_table(ACPI_SIGNATURE_HPET);
    const char* reason = "";

    hpet_address = 0;
    if (!table) {
        return ACPI_NOT_FOUND;
    }
    if (acpi_validate_table_header(table, 0, &reason) != ACPI_SUCCESS) {
        serial_printf("ACPI: REJECT HPET: %s\n", reason);
        return ACPI_ERROR;
    }
    if (table->length < sizeof(hpet_t)) {
        serial_puts("ACPI: REJECT HPET: length smaller than the HPET table\n");
        return ACPI_ERROR;
    }

    hpet_t hpet;
    __builtin_memcpy(&hpet, table, sizeof(hpet));
    hpet_address = hpet.address;
    serial_printf("ACPI: HPET table address=%lx address_space=%u\n",
                  hpet.address, (unsigned)hpet.address_space_id);
    return ACPI_SUCCESS;
}

uint64_t acpi_get_hpet_address(void) {
    return hpet_address;
}

void acpi_report_platform(void) {
    cpuid_regs_t features;
    cpuid(1, &features);

    int apic = (features.edx & CPUID_APIC) != 0;
    int tsc = (features.edx & CPUID_TSC) != 0;
    int tsc_deadline = (features.ecx & CPUID_TSC_DEADLINE) != 0;

    serial_printf("ACPI: platform local_apic=%x ioapic=%x ioapic_gsi_base=%x\n",
                  (unsigned)madt_local_apic_address,
                  (unsigned)madt_ioapic_address,
                  (unsigned)madt_ioapic_gsi_base);
    serial_printf("ACPI: timer capability apic=%d tsc=%d tsc_deadline=%d hpet=%lx source=PIT\n",
                  apic, tsc, tsc_deadline, hpet_address);
    serial_puts("ACPI: interrupt delivery PIC fallback (LAPIC/IOAPIC discovery only)\n");
}

/* Bring up ACPI discovery. `candidate` is a caller-supplied RSDP for host
 * fixture tests; NULL means scan the firmware areas. */
int acpi_init_with_rsdp(rsdp_v2_t* candidate) {
    acpi_reset_state();

    if (candidate) {
        const char* reason = "";
        if (acpi_validate_rsdp(candidate, 0, &reason) != ACPI_SUCCESS) {
            serial_printf("ACPI: REJECT supplied RSDP: %s\n", reason);
            return ACPI_ERROR;
        }
        rsdp = candidate;
        serial_printf("ACPI: RSDP accepted at %lx revision=%u\n",
                      (uint64_t)(uintptr_t)rsdp, (unsigned)rsdp->revision);
    } else {
        rsdp = acpi_find_rsdp();
        if (!rsdp) {
            serial_puts("ACPI: no valid RSDP found; ACPI discovery disabled\n");
            return ACPI_NOT_FOUND;
        }
    }

    acpi_available = 1;
    acpi_print_table_info();

    madt_t* madt = acpi_parse_madt();
    if (madt) {
        (void)acpi_parse_madt_entries(madt);
    } else {
        serial_puts("ACPI: MADT not found or rejected\n");
    }

    acpi_table_header_t* tpm2 = acpi_find_table(ACPI_SIGNATURE_TPM2);
    if (tpm2) {
        (void)acpi_parse_tpm2(tpm2);
    } else {
        serial_puts("ACPI: TPM2 table absent\n");
    }

    if (acpi_probe_hpet() == ACPI_NOT_FOUND) {
        serial_puts("ACPI: HPET table absent\n");
    }

    acpi_report_platform();
    return ACPI_SUCCESS;
}

int acpi_init(void) {
    return acpi_init_with_rsdp(NULL);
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
    acpi_print_fixed(rsdp->signature, 8);
    if (rsdp->revision >= ACPI_RSDP_REVISION_2) {
        serial_printf(" revision=%u length=%u rsdt=%x xsdt=%lx\n",
                      (unsigned)rsdp->revision, rsdp->length,
                      (unsigned)rsdp->rsdt_address, rsdp->xsdt_address);
    } else {
        /* Bytes past the 20-byte v1 structure are not part of the RSDP. */
        serial_printf(" revision=%u rsdt=%x xsdt=none\n",
                      (unsigned)rsdp->revision,
                      (unsigned)rsdp->rsdt_address);
    }
    serial_puts("ACPI:     OEM ID: ");
    acpi_print_fixed(rsdp->oem_id, ACPI_OEM_ID_LEN);
    serial_puts("\n");

    /* FADT: use the real table header for bounds/signature checking. */
    fadt = acpi_parse_fadt();
    if (fadt) {
        hdr = (acpi_table_header_t*)fadt;
        serial_puts("ACPI:   FADT: ");
        acpi_print_fixed(hdr->signature, 4);
        serial_printf(" length=%u revision=%u\n",
                      hdr->length, (unsigned)hdr->revision);
        serial_puts("ACPI:     OEM ID: ");
        acpi_print_fixed(hdr->oem_id, 6);
        serial_puts("\n");
    } else {
        serial_puts("ACPI:   FADT: not found\n");
    }

    /* MADT. */
    madt = acpi_parse_madt();
    if (madt) {
        serial_puts("ACPI:   MADT: ");
        acpi_print_fixed(madt->header.signature, 4);
        serial_printf(" length=%u revision=%u local_apic_address=%x flags=%x\n",
                      madt->header.length, (unsigned)madt->header.revision,
                      (unsigned)madt->local_apic_address,
                      (unsigned)madt->flags);
        serial_puts("ACPI:     OEM ID: ");
        acpi_print_fixed(madt->header.oem_id, 6);
        serial_puts("\n");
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
