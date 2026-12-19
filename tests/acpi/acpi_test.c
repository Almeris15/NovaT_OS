/*
 * Host-side ACPI fixture test.
 *
 * Compiles kernel/drivers/acpi.c for the host and feeds it synthetic RSDP,
 * RSDT, XSDT, FADT, MADT, TPM2 and HPET tables. Every malformed fixture must be
 * rejected with a diagnostic, and none may loop or read past the table bounds.
 */

#include <drivers/acpi.h>

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

/* The kernel include path shadows the libc <string.h>; strstr is only needed
 * by this test, so declare it directly. */
char* strstr(const char* haystack, const char* needle);

#define FX_CAPACITY (4u * 1024u * 1024u)
#define OUTPUT_CAPACITY 65536u

static uint8_t* fixture_memory;
static size_t fixture_used;
static char output[OUTPUT_CAPACITY];
static size_t output_length;
static int failures;

/* ------------------------------------------------------------------------- */
/* Serial stubs used by acpi.c                                               */
/* ------------------------------------------------------------------------- */

void serial_putc(char c) {
    if (output_length + 1 < OUTPUT_CAPACITY) {
        output[output_length++] = c;
        output[output_length] = '\0';
    }
}

void serial_puts(const char* str) {
    while (*str) {
        serial_putc(*str++);
    }
}

int serial_can_write(void) {
    return 1;
}

void serial_printf(const char* fmt, ...) {
    char buffer[1024];
    va_list args;
    va_start(args, fmt);
    int written = vsnprintf(buffer, sizeof(buffer), fmt, args);
    va_end(args);
    if (written < 0) {
        return;
    }
    for (int i = 0; i < written && buffer[i] != '\0'; i++) {
        serial_putc(buffer[i]);
    }
}

void debug_print(const char* fmt, ...) {
    (void)fmt;
}

/* ------------------------------------------------------------------------- */
/* Fixture helpers                                                           */
/* ------------------------------------------------------------------------- */

static void* fx_alloc(size_t size, size_t alignment) {
    size_t offset = (fixture_used + alignment - 1) & ~(alignment - 1);
    if (offset + size > FX_CAPACITY) {
        fprintf(stderr, "fixture allocator exhausted\n");
        exit(2);
    }
    void* result = fixture_memory + offset;
    fixture_used = offset + size;
    memset(result, 0, size);
    return result;
}

static void fx_reset(void) {
    fixture_used = 0;
    memset(fixture_memory, 0, FX_CAPACITY);
}

static void fx_table_checksum(void* table, uint32_t length) {
    uint8_t* bytes = (uint8_t*)table;
    bytes[9] = 0;
    uint8_t sum = 0;
    for (uint32_t i = 0; i < length; i++) {
        sum = (uint8_t)(sum + bytes[i]);
    }
    bytes[9] = (uint8_t)(0u - sum);
}

static acpi_table_header_t* fx_table(const char* signature, uint32_t length,
                                     uint8_t revision) {
    acpi_table_header_t* table =
        (acpi_table_header_t*)fx_alloc(length, 16);
    memcpy(table->signature, signature, 4);
    table->length = length;
    table->revision = revision;
    memcpy(table->oem_id, "NOVATS", 6);
    memcpy(table->oem_table_id, "FIXTURE ", 8);
    table->oem_revision = 1;
    table->creator_id = 0x54534554; /* "TEST" */
    table->creator_revision = 1;
    return table;
}

static rsdp_v2_t* fx_rsdp(uint8_t revision, uint64_t root_address,
                          int use_xsdt, int corrupt_checksum) {
    rsdp_v2_t* rsdp = (rsdp_v2_t*)fx_alloc(sizeof(rsdp_v2_t), 16);
    memcpy(rsdp->signature, ACPI_SIGNATURE_RSDP, 8);
    memcpy(rsdp->oem_id, "NOVATS", 6);
    rsdp->revision = revision;

    if (revision >= ACPI_RSDP_REVISION_2) {
        rsdp->length = sizeof(rsdp_v2_t);
        if (use_xsdt) {
            rsdp->xsdt_address = root_address;
        } else {
            rsdp->rsdt_address = (uint32_t)root_address;
        }
        rsdp->checksum = 0;
        uint8_t sum = 0;
        for (uint32_t i = 0; i < sizeof(rsdp_v1_t); i++) {
            sum = (uint8_t)(sum + ((uint8_t*)rsdp)[i]);
        }
        rsdp->checksum = (uint8_t)(0u - sum);

        rsdp->extended_checksum = 0;
        sum = 0;
        for (uint32_t i = 0; i < rsdp->length; i++) {
            sum = (uint8_t)(sum + ((uint8_t*)rsdp)[i]);
        }
        rsdp->extended_checksum = (uint8_t)(0u - sum);
    } else {
        rsdp->length = 0;
        rsdp->rsdt_address = (uint32_t)root_address;
        rsdp->checksum = 0;
        uint8_t sum = 0;
        for (uint32_t i = 0; i < sizeof(rsdp_v1_t); i++) {
            sum = (uint8_t)(sum + ((uint8_t*)rsdp)[i]);
        }
        rsdp->checksum = (uint8_t)(0u - sum);
    }

    if (corrupt_checksum) {
        rsdp->checksum = (uint8_t)(rsdp->checksum + 1);
    }
    return rsdp;
}

static acpi_table_header_t* fx_xsdt(acpi_table_header_t* const* tables,
                                    int count) {
    uint32_t length = (uint32_t)(sizeof(acpi_table_header_t) +
                                 (uint32_t)count * sizeof(xsdt_entry_t));
    acpi_table_header_t* root = fx_table(ACPI_SIGNATURE_XSDT, length, 1);
    xsdt_entry_t* entries = (xsdt_entry_t*)((uint8_t*)root +
                                            sizeof(acpi_table_header_t));
    for (int i = 0; i < count; i++) {
        entries[i].address = (uint64_t)(uintptr_t)tables[i];
    }
    fx_table_checksum(root, length);
    return root;
}

static acpi_table_header_t* fx_rsdt(acpi_table_header_t* const* tables,
                                    int count) {
    uint32_t length = (uint32_t)(sizeof(acpi_table_header_t) +
                                 (uint32_t)count * sizeof(rsdt_entry_t));
    acpi_table_header_t* root = fx_table(ACPI_SIGNATURE_RSDT, length, 1);
    rsdt_entry_t* entries = (rsdt_entry_t*)((uint8_t*)root +
                                            sizeof(acpi_table_header_t));
    for (int i = 0; i < count; i++) {
        uintptr_t address = (uintptr_t)tables[i];
        if (address > 0xFFFFFFFFu) {
            return NULL;
        }
        entries[i].address = (uint32_t)address;
    }
    fx_table_checksum(root, length);
    return root;
}

/* MADT fixture modes. */
#define MADT_NORMAL 0
#define MADT_ZERO_LENGTH_ENTRY 1
#define MADT_ENTRY_OVERRUN 2
#define MADT_TRUNCATED_HEADER 3

static madt_t* fx_madt(int mode) {
    if (mode == MADT_TRUNCATED_HEADER) {
        uint32_t length = sizeof(acpi_table_header_t) + 4;
        madt_t* madt = (madt_t*)fx_alloc(length, 16);
        acpi_table_header_t header;
        memcpy(&header, &madt->header, sizeof(header));
        memcpy(header.signature, ACPI_SIGNATURE_MADT, 4);
        header.length = length;
        header.revision = 3;
        memcpy(&madt->header, &header, sizeof(header));
        madt->local_apic_address = 0xFEE00000;
        madt->flags = 1;
        fx_table_checksum(madt, length);
        return madt;
    }

    uint8_t entries[128];
    size_t offset = 0;

    madt_local_apic_t lapic;
    memset(&lapic, 0, sizeof(lapic));
    lapic.type = MADT_TYPE_LOCAL_APIC;
    lapic.length = sizeof(lapic);
    lapic.processor_id = 0;
    lapic.apic_id = 0;
    lapic.flags = 1;
    memcpy(entries + offset, &lapic, sizeof(lapic));
    offset += sizeof(lapic);

    madt_ioapic_t ioapic;
    memset(&ioapic, 0, sizeof(ioapic));
    ioapic.type = MADT_TYPE_IOAPIC;
    ioapic.length = sizeof(ioapic);
    ioapic.ioapic_id = 0;
    ioapic.ioapic_address = 0xFEC00000;
    ioapic.global_system_interrupt_base = 0;
    memcpy(entries + offset, &ioapic, sizeof(ioapic));
    offset += sizeof(ioapic);

    madt_interrupt_source_t isrc0;
    memset(&isrc0, 0, sizeof(isrc0));
    isrc0.type = MADT_TYPE_INTERRUPT_SOURCE;
    isrc0.length = sizeof(isrc0);
    isrc0.bus = 0;
    isrc0.source = 0;
    isrc0.global_system_interrupt = 2;
    isrc0.flags = 0;
    memcpy(entries + offset, &isrc0, sizeof(isrc0));
    offset += sizeof(isrc0);

    madt_interrupt_source_t isrc9;
    memset(&isrc9, 0, sizeof(isrc9));
    isrc9.type = MADT_TYPE_INTERRUPT_SOURCE;
    isrc9.length = sizeof(isrc9);
    isrc9.bus = 0;
    isrc9.source = 9;
    isrc9.global_system_interrupt = 9;
    isrc9.flags = 0x000D; /* active low, level triggered */
    memcpy(entries + offset, &isrc9, sizeof(isrc9));
    offset += sizeof(isrc9);

    madt_local_apic_nmi_t lapic_nmi;
    memset(&lapic_nmi, 0, sizeof(lapic_nmi));
    lapic_nmi.type = MADT_TYPE_LOCAL_APIC_NMI;
    lapic_nmi.length = sizeof(lapic_nmi);
    lapic_nmi.processor_id = 0xFF;
    lapic_nmi.flags = 0x0005;
    lapic_nmi.lint = 1;
    memcpy(entries + offset, &lapic_nmi, sizeof(lapic_nmi));
    offset += sizeof(lapic_nmi);

    madt_local_apic_address_override_t override;
    memset(&override, 0, sizeof(override));
    override.type = MADT_TYPE_LOCAL_APIC_ADDRESS_OVR;
    override.length = sizeof(override);
    override.local_apic_address = 0xFEE00000;
    memcpy(entries + offset, &override, sizeof(override));
    offset += sizeof(override);

    if (mode == MADT_ZERO_LENGTH_ENTRY) {
        entries[offset++] = 0x7F; /* unknown type */
        entries[offset++] = 0x00; /* zero length must be rejected */
    } else if (mode == MADT_ENTRY_OVERRUN) {
        entries[offset++] = 0x7F;
        entries[offset++] = 0x40; /* claims 64 bytes past the table end */
    }

    uint32_t length = (uint32_t)(sizeof(madt_t) + offset);
    madt_t* madt = (madt_t*)fx_alloc(length, 16);
    acpi_table_header_t header;
    memcpy(&header, &madt->header, sizeof(header));
    memcpy(header.signature, ACPI_SIGNATURE_MADT, 4);
    header.length = length;
    header.revision = 3;
    memcpy(&madt->header, &header, sizeof(header));
    madt->local_apic_address = 0xFEE00000;
    madt->flags = 1;
    memcpy((uint8_t*)madt + sizeof(madt_t), entries, offset);
    fx_table_checksum(madt, length);
    return madt;
}

static tpm2_t* fx_tpm2(void) {
    tpm2_t* tpm = (tpm2_t*)fx_alloc(sizeof(tpm2_t), 16);
    acpi_table_header_t header;
    memcpy(&header, &tpm->header, sizeof(header));
    memcpy(header.signature, ACPI_SIGNATURE_TPM2, 4);
    header.length = sizeof(tpm2_t);
    header.revision = 4;
    memcpy(&tpm->header, &header, sizeof(header));
    tpm->platform_class = 0;
    tpm->control_area = 0xFED40000;
    tpm->start_method = 7; /* CRB */
    fx_table_checksum(tpm, sizeof(tpm2_t));
    return tpm;
}

static hpet_t* fx_hpet(void) {
    hpet_t* hpet = (hpet_t*)fx_alloc(sizeof(hpet_t), 16);
    acpi_table_header_t header;
    memcpy(&header, &hpet->header, sizeof(header));
    memcpy(header.signature, ACPI_SIGNATURE_HPET, 4);
    header.length = sizeof(hpet_t);
    header.revision = 1;
    memcpy(&hpet->header, &header, sizeof(header));
    hpet->event_timer_block_id = 0x8086A201;
    hpet->address_space_id = 0;
    hpet->address = 0xFED00000;
    fx_table_checksum(hpet, sizeof(hpet_t));
    return hpet;
}

/* ------------------------------------------------------------------------- */
/* Assertions                                                                */
/* ------------------------------------------------------------------------- */

static void expect(int condition, const char* message) {
    if (!condition) {
        failures++;
        printf("[acpi-test] FAIL: %s\n", message);
    }
}

static void expect_contains(const char* needle, const char* message) {
    if (!strstr(output, needle)) {
        failures++;
        printf("[acpi-test] FAIL: %s (missing '%s')\n", message, needle);
        printf("--- captured ACPI output ---\n%s\n----------------------------\n",
               output);
    }
}

static void reset_output(void) {
    output_length = 0;
    output[0] = '\0';
}

/* ------------------------------------------------------------------------- */
/* Tests                                                                     */
/* ------------------------------------------------------------------------- */

static void test_valid_xsdt_tree(void) {
    fx_reset();
    reset_output();

    madt_t* madt = fx_madt(MADT_NORMAL);
    acpi_table_header_t* fadt = fx_table(ACPI_SIGNATURE_FADT, 116, 5);
    fx_table_checksum(fadt, 116);
    tpm2_t* tpm = fx_tpm2();
    hpet_t* hpet = fx_hpet();

    acpi_table_header_t* tables[4] = {
        fadt, (acpi_table_header_t*)madt, (acpi_table_header_t*)tpm,
        (acpi_table_header_t*)hpet
    };
    acpi_table_header_t* xsdt = fx_xsdt(tables, 4);
    rsdp_v2_t* rsdp = fx_rsdp(ACPI_RSDP_REVISION_2, (uint64_t)(uintptr_t)xsdt,
                              1, 0);

    int status = acpi_init_with_rsdp(rsdp);
    expect(status == ACPI_SUCCESS, "valid XSDT tree should be accepted");
    expect(acpi_get_local_apic_address() == 0xFEE00000,
           "LAPIC address from MADT");
    expect(acpi_get_ioapic_address() == 0xFEC00000,
           "I/O APIC address from MADT");
    expect(acpi_get_irq_override_count() == 2,
           "both interrupt source overrides are stored");

    uint32_t gsi = 0;
    uint16_t flags = 0;
    expect(acpi_get_irq_override(0, &gsi, &flags) == 0 && gsi == 2,
           "ISA IRQ0 override maps to GSI 2");
    expect(acpi_get_irq_override(9, &gsi, &flags) == 0 && gsi == 9 &&
               flags == 0x000D,
           "ISA IRQ9 override carries its flags");
    expect(acpi_get_irq_override(3, &gsi, &flags) == -1,
           "absent IRQ override reports the identity mapping");

    acpi_tpm2_info_t tpm_info;
    expect(acpi_tpm2_present() == 1, "TPM2 table is reported present");
    expect(acpi_get_tpm2_info(&tpm_info) == ACPI_SUCCESS &&
               tpm_info.start_method == 7 &&
               tpm_info.control_area == 0xFED40000,
           "TPM2 start method and control area are parsed");
    expect(acpi_get_hpet_address() == 0xFED00000,
           "HPET address is parsed");

    expect_contains("ACPI: MADT summary", "MADT summary diagnostic");
    expect_contains("ACPI: TPM2 table", "TPM2 diagnostic");
    expect_contains("ACPI: HPET table", "HPET diagnostic");
    expect_contains("ACPI: timer capability", "timer capability diagnostic");
    expect_contains("ACPI: interrupt delivery PIC fallback",
                    "PIC fallback diagnostic");
}

static void test_valid_rsdt_tree(void) {
    fx_reset();
    reset_output();

    madt_t* madt = fx_madt(MADT_NORMAL);
    acpi_table_header_t* fadt = fx_table(ACPI_SIGNATURE_FADT, 116, 3);
    fx_table_checksum(fadt, 116);

    acpi_table_header_t* tables[2] = {fadt, (acpi_table_header_t*)madt};
    acpi_table_header_t* rsdt = fx_rsdt(tables, 2);
    if (!rsdt) {
        printf("[acpi-test] SKIP: RSDT fixture is above 4 GiB\n");
        return;
    }
    rsdp_v2_t* rsdp = fx_rsdp(ACPI_RSDP_REVISION_1,
                              (uint64_t)(uintptr_t)rsdt, 0, 0);

    int status = acpi_init_with_rsdp(rsdp);
    expect(status == ACPI_SUCCESS, "valid RSDT tree should be accepted");
    expect(acpi_get_local_apic_address() == 0xFEE00000,
           "RSDT uses 32-bit entries and the table header length");
    expect_contains("ACPI: MADT summary", "RSDT MADT summary diagnostic");
}

static void test_bad_rsdp_checksum(void) {
    fx_reset();
    reset_output();

    madt_t* madt = fx_madt(MADT_NORMAL);
    acpi_table_header_t* tables[1] = {(acpi_table_header_t*)madt};
    acpi_table_header_t* xsdt = fx_xsdt(tables, 1);
    rsdp_v2_t* rsdp = fx_rsdp(ACPI_RSDP_REVISION_2, (uint64_t)(uintptr_t)xsdt,
                              1, 1);

    expect(acpi_init_with_rsdp(rsdp) == ACPI_ERROR,
           "RSDP with a bad checksum must be rejected");
    expect_contains("REJECT supplied RSDP", "RSDP rejection diagnostic");
    expect_contains("checksum", "RSDP checksum reason");
}

static void test_truncated_v2_rsdp(void) {
    fx_reset();
    reset_output();

    rsdp_v2_t* rsdp = fx_rsdp(ACPI_RSDP_REVISION_2, 0, 1, 0);
    rsdp->length = 16;
    /* Recompute both checksums so the length check is what rejects it. */
    rsdp->checksum = 0;
    uint8_t sum = 0;
    for (uint32_t i = 0; i < sizeof(rsdp_v1_t); i++) {
        sum = (uint8_t)(sum + ((uint8_t*)rsdp)[i]);
    }
    rsdp->checksum = (uint8_t)(0u - sum);
    rsdp->extended_checksum = 0;

    expect(acpi_init_with_rsdp(rsdp) == ACPI_ERROR,
           "v2 RSDP with a short length must be rejected");
    expect_contains("length too small", "short RSDP reason");
}

static void test_bad_table_checksum(void) {
    fx_reset();
    reset_output();

    madt_t* madt = fx_madt(MADT_NORMAL);
    ((uint8_t*)madt)[20] ^= 0xFF; /* corrupt the body, keep the length valid */
    acpi_table_header_t* tables[1] = {(acpi_table_header_t*)madt};
    acpi_table_header_t* xsdt = fx_xsdt(tables, 1);
    rsdp_v2_t* rsdp = fx_rsdp(ACPI_RSDP_REVISION_2, (uint64_t)(uintptr_t)xsdt,
                              1, 0);

    expect(acpi_init_with_rsdp(rsdp) == ACPI_SUCCESS,
           "a bad child table must not abort boot");
    expect(acpi_get_local_apic_address() == 0,
           "a rejected MADT contributes no LAPIC address");
    expect_contains("ACPI: REJECT table", "child table rejection diagnostic");
    expect_contains("checksum mismatch", "child table checksum reason");
}

static void test_madt_zero_length_entry(void) {
    fx_reset();
    reset_output();

    madt_t* madt = fx_madt(MADT_ZERO_LENGTH_ENTRY);
    expect(acpi_parse_madt_entries(madt) == ACPI_ERROR,
           "zero-length MADT entry must be rejected");
    expect_contains("entry with invalid length", "zero-length entry reason");
}

static void test_madt_entry_overrun(void) {
    fx_reset();
    reset_output();

    madt_t* madt = fx_madt(MADT_ENTRY_OVERRUN);
    expect(acpi_parse_madt_entries(madt) == ACPI_ERROR,
           "MADT entry past the table end must be rejected");
    expect_contains("entry extends past table end", "overrun entry reason");
}

static void test_madt_truncated_header(void) {
    fx_reset();
    reset_output();

    madt_t* madt = fx_madt(MADT_TRUNCATED_HEADER);
    expect(acpi_parse_madt_entries(madt) == ACPI_ERROR,
           "MADT shorter than its fixed header must be rejected");
    expect_contains("length smaller than the MADT header",
                    "short MADT reason");
}

static void test_table_length_limit(void) {
    fx_reset();
    reset_output();

    acpi_table_header_t* table = fx_table("TEST", 40, 1);
    table->length = ACPI_TABLE_MAX_LENGTH + 1;
    const char* reason = "";
    expect(acpi_validate_table_header(table, 40, &reason) == ACPI_ERROR,
           "oversized table must be rejected without reading it");
    expect(reason != NULL && strstr(reason, "sanity limit") != NULL,
           "oversized table reason");
}

static void test_non_rsdp_candidate(void) {
    fx_reset();
    reset_output();

    uint8_t* bogus = (uint8_t*)fx_alloc(sizeof(rsdp_v2_t), 16);
    memcpy(bogus, "NOTRSDP!", 8);
    expect(acpi_init_with_rsdp((rsdp_v2_t*)bogus) == ACPI_ERROR,
           "non-RSDP candidate must be rejected");
    expect_contains("signature mismatch", "signature rejection reason");
}

/* Deterministic mutation fuzzing over the ACPI parser entry points. Every
 * mutation must be accepted or rejected cleanly; bounds checks must keep the
 * parser from reading past the fixture or looping on malformed entries. */
static void test_parser_fuzz(void) {
    fx_reset();
    reset_output();

    uint32_t rng = 0x13579BDFu;
    const char* reason = "";
    int fuzz_ok = 1;
    int rejected = 0;

    rsdp_v2_t* rsdp = fx_rsdp(ACPI_RSDP_REVISION_2, 0, 1, 0);
    rsdp_v2_t rsdp_orig = *rsdp;
    for (int i = 0; i < 300; i++) {
        *rsdp = rsdp_orig;
        rng = rng * 1664525u + 1013904223u;
        uint32_t offset = (rng >> 8) % sizeof(rsdp_v2_t);
        rng = rng * 1664525u + 1013904223u;
        ((uint8_t*)rsdp)[offset] ^= (uint8_t)(1u << (rng & 7u));
        reset_output();
        if (acpi_validate_rsdp(rsdp, sizeof(rsdp_v2_t), &reason) !=
            ACPI_SUCCESS) {
            rejected++;
        }
    }
    *rsdp = rsdp_orig;
    if (rejected == 0) fuzz_ok = 0;

    /* High-level init: mutate only non-address bytes so the root table stays
     * mapped, plus the root header while leaving the XSDT entries intact. */
    madt_t* madt = fx_madt(MADT_NORMAL);
    acpi_table_header_t* tables[1] = {(acpi_table_header_t*)madt};
    acpi_table_header_t* xsdt = fx_xsdt(tables, 1);
    rsdp = fx_rsdp(ACPI_RSDP_REVISION_2, (uint64_t)(uintptr_t)xsdt, 1, 0);
    rsdp_orig = *rsdp;
    for (int i = 0; i < 300; i++) {
        *rsdp = rsdp_orig;
        rng = rng * 1664525u + 1013904223u;
        uint32_t offset = (rng >> 8) % sizeof(rsdp_v2_t);
        if (offset < 16) {
            rng = rng * 1664525u + 1013904223u;
            ((uint8_t*)rsdp)[offset] ^= (uint8_t)(1u << (rng & 7u));
        } else if (offset >= 20 && offset < 24) {
            ((uint8_t*)rsdp)[offset] ^= 0xFF;
        }
        reset_output();
        int rc = acpi_init_with_rsdp(rsdp);
        if (rc != ACPI_SUCCESS && rc != ACPI_ERROR) fuzz_ok = 0;
    }
    *rsdp = rsdp_orig;

    /* Mutate the root table header while preserving the entry area. */
    acpi_table_header_t xsdt_orig = *xsdt;
    for (int i = 0; i < 200; i++) {
        *xsdt = xsdt_orig;
        rng = rng * 1664525u + 1013904223u;
        uint32_t offset = (rng >> 8) % sizeof(acpi_table_header_t);
        rng = rng * 1664525u + 1013904223u;
        ((uint8_t*)xsdt)[offset] ^= (uint8_t)(1u << (rng & 7u));
        reset_output();
        int rc = acpi_init_with_rsdp(rsdp);
        if (rc != ACPI_SUCCESS && rc != ACPI_ERROR) fuzz_ok = 0;
    }
    *xsdt = xsdt_orig;
    if (acpi_init_with_rsdp(rsdp) != ACPI_SUCCESS) fuzz_ok = 0;

    /* Mutate the MADT body, sometimes with a repaired checksum so the entry
     * walk runs on malformed entry tables. */
    madt_t* fuzz_madt = fx_madt(MADT_NORMAL);
    uint32_t madt_len = fuzz_madt->header.length;
    uint8_t madt_orig[512];
    if (madt_len > sizeof(madt_orig) || madt_len < sizeof(madt_t)) {
        fuzz_ok = 0;
    } else {
        memcpy(madt_orig, fuzz_madt, madt_len);
        for (int i = 0; i < 400; i++) {
            memcpy(fuzz_madt, madt_orig, madt_len);
            rng = rng * 1664525u + 1013904223u;
            uint32_t offset = (rng >> 8) % madt_len;
            rng = rng * 1664525u + 1013904223u;
            ((uint8_t*)fuzz_madt)[offset] ^= (uint8_t)(1u << (rng & 7u));
            int recompute = (i % 2) == 0;
            if (recompute) {
                uint32_t length = fuzz_madt->header.length;
                if (length < sizeof(acpi_table_header_t) ||
                    length > (1024u * 1024u)) {
                    length = madt_len;
                }
                fx_table_checksum(fuzz_madt, length);
            }
            reset_output();
            int rc = acpi_parse_madt_entries(fuzz_madt);
            if (rc == ACPI_ERROR) rejected++;
        }
    }
    if (rejected == 0) fuzz_ok = 0;

    if (fuzz_ok) {
        printf("[acpi-fuzz] deterministic mutations PASS\n");
    } else {
        printf("[acpi-fuzz] deterministic mutations FAIL\n");
        failures++;
    }
}

int main(void) {
    fixture_memory = mmap(NULL, FX_CAPACITY, PROT_READ | PROT_WRITE,
                          MAP_PRIVATE | MAP_ANONYMOUS | MAP_32BIT, -1, 0);
    if (fixture_memory == MAP_FAILED) {
        perror("mmap");
        return 2;
    }

    test_valid_xsdt_tree();
    test_valid_rsdt_tree();
    test_bad_rsdp_checksum();
    test_truncated_v2_rsdp();
    test_bad_table_checksum();
    test_madt_zero_length_entry();
    test_madt_entry_overrun();
    test_madt_truncated_header();
    test_table_length_limit();
    test_non_rsdp_candidate();
    test_parser_fuzz();

    if (failures != 0) {
        printf("[acpi-test] FAIL: %d fixture check(s) failed\n", failures);
        return 1;
    }
    printf("[acpi-test] PASS: ACPI fixtures validated, malformed tables rejected\n");
    return 0;
}
