#ifndef _ACPI_H
#define _ACPI_H

#include <stdint.h>

/* ACPI Signature types */
#define ACPI_SIGNATURE_RSDP   "RSD PTR "
#define ACPI_SIGNATURE_RSDT   "RSDT"
#define ACPI_SIGNATURE_XSDT   "XSDT"
#define ACPI_SIGNATURE_FADT   "FACP"
#define ACPI_SIGNATURE_MADT   "APIC"
#define ACPI_SIGNATURE_DSDT   "DSDT"
#define ACPI_SIGNATURE_TPM2   "TPM2"
#define ACPI_SIGNATURE_HPET   "HPET"

/* Sanity bounds used before touching firmware-provided tables. */
#define ACPI_TABLE_MAX_LENGTH (1024U * 1024U)
#define ACPI_RSDP_MAX_LENGTH  4096U
#define ACPI_MAX_IRQ_OVERRIDES 16U

/* MADT entry types */
#define MADT_TYPE_LOCAL_APIC             0
#define MADT_TYPE_IOAPIC                 1
#define MADT_TYPE_INTERRUPT_SOURCE       2
#define MADT_TYPE_NMI_SOURCE             3
#define MADT_TYPE_LOCAL_APIC_NMI         4
#define MADT_TYPE_LOCAL_APIC_ADDRESS_OVR 5
#define ACPI_SIGNATURE_SSDT   "SSDT"
#define ACPI_SIGNATURE_SBST   "SBST"
#define ACPI_SIGNATURE_PRT    "_PRT"

/* RSDP Revision */
#define ACPI_RSDP_REVISION_1  0
#define ACPI_RSDP_REVISION_2  2

/* OEM ID length */
#define ACPI_OEM_ID_LEN       6
#define ACPI_TABLE_ID_LEN     8
#define ACPI_OEM_TABLE_ID_LEN 8

/* RSDP structure (version 1) */
typedef struct __attribute__((packed)) {
    char     signature[8];      /* "RSD PTR " */
    uint8_t  checksum;
    char     oem_id[6];
    uint8_t  revision;
    uint32_t rsdt_address;
} rsdp_v1_t;

/* RSDP structure (version 2) */
typedef struct __attribute__((packed)) {
    char     signature[8];      /* "RSD PTR " */
    uint8_t  checksum;
    char     oem_id[6];
    uint8_t  revision;
    uint32_t rsdt_address;
    uint32_t length;
    uint64_t xsdt_address;
    uint8_t  extended_checksum;
    uint8_t  reserved[3];
} rsdp_v2_t;

/* RSDT entry (32-bit) */
typedef struct {
    uint32_t address;
} rsdt_entry_t;

/* XSDT entry (64-bit) */
typedef struct {
    uint64_t address;
} xsdt_entry_t;

/* FADT (Fixed ACPI Description Table) */
typedef struct {
    uint16_t signature;
    uint16_t length;
    uint8_t  revision;
    uint8_t  checksum;
    char     oem_id[6];
    uint16_t oem_table_id;
    uint8_t  oem_revision;
    uint32_t creator_id;
    uint32_t creator_revision;
    /* ... expanded FADT fields ... */
    uint32_t fadt_length;
    uint32_t hardware_reduction;
    uint8_t  global_lock_register;
    uint8_t  global_lock_value;
    uint32_t acpi_status;
    uint32_t pm1a_event_block;
    uint32_t pm1b_event_block;
    uint32_t pm1a_control_block;
    uint32_t pm1b_control_block;
    uint32_t pm2_control_block;
    uint32_t pm_timer_block;
    uint32_t gpe0_block;
    uint32_t gpe1_block;
    uint8_t  pm1_event_length;
    uint8_t  pm1_control_length;
    uint8_t  pm2_control_length;
    uint8_t  pm_timer_length;
    uint8_t  gpe0_register_length;
    uint8_t  gpe1_register_length;
    uint8_t  gpe1_base;
    uint8_t  cst_control;
    uint16_t worst_c2_latency;
    uint16_t worst_c3_latency;
    uint16_t flush_size;
    uint16_t flush_stride;
    uint8_t  duty_offset;
    uint8_t  duty_width;
    uint8_t  day_alarm;
    uint8_t  month_alarm;
    uint8_t  century;
    uint16_t iospace_lock;
    uint32_t pmbase;
    uint8_t  platform_io_space_length;
    uint8_t  reserved2;
} fadt_t;

/* ACPI table header (common to all tables) */
typedef struct {
    char     signature[4];
    uint32_t length;
    uint8_t  revision;
    uint8_t  checksum;
    char     oem_id[6];
    char     oem_table_id[8];
    uint32_t oem_revision;
    uint32_t creator_id;
    uint32_t creator_revision;
} acpi_table_header_t;

/* MADT (Multiple APIC Description Table) */
typedef struct {
    acpi_table_header_t header;
    uint32_t local_apic_address;
    uint32_t flags;
    /* APIC entries follow */
} __attribute__((packed)) madt_t;

/* MADT entry header */
typedef struct {
    uint8_t type;
    uint8_t length;
} __attribute__((packed)) madt_entry_header_t;

/* Processor Local APIC (type 0) */
typedef struct {
    uint8_t  type;      /* MADT_TYPE_LOCAL_APIC */
    uint8_t  length;
    uint8_t  processor_id;
    uint8_t  apic_id;
    uint32_t flags;     /* bit 0: enabled, bit 1: online capable */
} __attribute__((packed)) madt_local_apic_t;

/* IO APIC (type 1) */
typedef struct {
    uint8_t  type;                   /* MADT_TYPE_IOAPIC */
    uint8_t  length;
    uint8_t  ioapic_id;
    uint8_t  reserved;
    uint32_t ioapic_address;
    uint32_t global_system_interrupt_base;
} __attribute__((packed)) madt_ioapic_t;

/* Interrupt Source Override (type 2) */
typedef struct {
    uint8_t  type;                   /* MADT_TYPE_INTERRUPT_SOURCE (IRQ type) */
    uint8_t  length;
    uint8_t  bus;
    uint8_t  source;                 /* IRQ source */
    uint32_t global_system_interrupt;
    uint16_t flags;                  /* IRQ flags (polarity/trigger mode) */
} __attribute__((packed)) madt_interrupt_source_t;

/* NMI Source (type 3) */
typedef struct {
    uint8_t  type;                   /* MADT_TYPE_NMI_SOURCE */
    uint8_t  length;
    uint16_t flags;
    uint32_t global_system_interrupt;
} __attribute__((packed)) madt_nmi_source_t;

/* Local APIC NMI (type 4) */
typedef struct {
    uint8_t  type;                   /* MADT_TYPE_LOCAL_APIC_NMI */
    uint8_t  length;
    uint8_t  processor_id;
    uint16_t flags;
    uint8_t  lint;
} __attribute__((packed)) madt_local_apic_nmi_t;

/* Local APIC Address Override (type 5) */
typedef struct {
    uint8_t  type;                   /* MADT_TYPE_LOCAL_APIC_ADDRESS_OVR */
    uint8_t  length;
    uint16_t reserved;
    uint64_t local_apic_address;
} __attribute__((packed)) madt_local_apic_address_override_t;

/* Interrupt Source Override (type 2), stored for later GSI lookups. */
typedef struct {
    uint8_t  bus;
    uint8_t  source;                 /* ISA IRQ number */
    uint32_t gsi;                    /* Remapped global system interrupt */
    uint16_t flags;                  /* Polarity / trigger mode */
} acpi_irq_override_t;

/* TPM2 ACPI table (ACPI 6.x, section 5.2.32). */
typedef struct {
    acpi_table_header_t header;
    uint16_t platform_class;
    uint16_t reserved;
    uint64_t control_area;
    uint32_t start_method;
} __attribute__((packed)) tpm2_t;

/* Parsed TPM2 discovery record. */
typedef struct {
    int      present;
    uint16_t platform_class;
    uint64_t control_area;
    uint32_t start_method;
} acpi_tpm2_info_t;

/* HPET ACPI table (IA-PC HPET Specification, section 3.2.4). */
typedef struct {
    acpi_table_header_t header;
    uint32_t event_timer_block_id;
    uint8_t  address_space_id;
    uint8_t  register_bit_width;
    uint8_t  register_bit_offset;
    uint8_t  reserved;
    uint64_t address;
    uint8_t  hpet_number;
    uint16_t minimum_tick;
    uint8_t  page_protection;
} __attribute__((packed)) hpet_t;

/* PIRQ routing entry (_PRT) */
typedef struct {
    uint32_t interrupt_number;
    uint32_t flags;
    uint8_t  pin;
    uint8_t  source;
} acpi_pirq_entry_t;

/* PCI routing entry (method) */
typedef struct {
    uint8_t  bus;
    uint8_t  device;
    uint8_t  pin;
    uint32_t interrupt;
} acpi_irq_entry_t;

/* PCI device info discovered via ACPI */
typedef struct {
    uint8_t  bus;
    uint8_t  device;
    uint8_t  function;
    uint8_t  class_code;
    uint8_t  subclass;
    uint32_t bar_count;
    uint32_t bars[6];
    uint8_t  interrupt_pin;
    uint32_t interrupt_line;
    const char* acpi_path;   /* _ADR path string */
} acpi_pci_device_t;

/* ACPI result codes */
#define ACPI_SUCCESS     0
#define ACPI_NOT_FOUND  -1
#define ACPI_ERROR      -2

/* Initialize ACPI subsystem. Scans the EBDA and BIOS ROM for a valid RSDP. */
int acpi_init(void);

/* Initialize ACPI discovery from a caller-supplied RSDP (used by the host
 * fixture test). Passing NULL performs the normal firmware scan. */
int acpi_init_with_rsdp(rsdp_v2_t* candidate);

/* Validate an RSDP and a table header. `available` is the number of bytes
 * known to be readable at that address, or 0 when only the ACPI sanity limit
 * applies. Returns ACPI_SUCCESS or ACPI_ERROR and sets `reason` on failure. */
int acpi_validate_rsdp(const rsdp_v2_t* candidate, uint32_t available,
                       const char** reason);
int acpi_validate_table_header(const acpi_table_header_t* header,
                               uint32_t available, const char** reason);

/* Find RSDP */
rsdp_v2_t* acpi_find_rsdp(void);

/* Find table by signature */
void* acpi_find_table(const char* signature);

/* Parse XSDT entries */
int acpi_parse_xsdt(xsdt_entry_t* entries, int count);

/* Parse FADT */
fadt_t* acpi_parse_fadt(void);

/* Parse MADT */
madt_t* acpi_parse_madt(void);

/* Walk MADT entries and discover local APICs / IOAPICs / interrupt sources */
int acpi_parse_madt_entries(madt_t* madt);

/* Get the local APIC physical address discovered from the MADT */
uint32_t acpi_get_local_apic_address(void);

/* Get the IOAPIC physical address discovered from the MADT */
uint32_t acpi_get_ioapic_address(void);

/* Get the IOAPIC global system interrupt base */
uint32_t acpi_get_ioapic_gsi_base(void);

/* Look up an ISA interrupt source override. Returns 0 and fills gsi/flags when
 * a MADT override exists, or -1 when the identity mapping applies. */
int acpi_get_irq_override(uint8_t isa_irq, uint32_t* gsi, uint16_t* flags);
int acpi_get_irq_override_count(void);

/* Parse and report the TPM2 and HPET tables. */
int acpi_parse_tpm2(const acpi_table_header_t* table);
int acpi_tpm2_present(void);
int acpi_get_tpm2_info(acpi_tpm2_info_t* out);
int acpi_probe_hpet(void);
uint64_t acpi_get_hpet_address(void);

/* Report LAPIC/IOAPIC addresses and timer capability. Interrupt delivery
 * remains on the PIC fallback; this only reports what the platform offers. */
void acpi_report_platform(void);

/* Print RSDP, FADT and MADT table info to serial (with bounds checking) */
void acpi_print_table_info(void);

/* Parse PCI routes from _PRT */
int acpi_parse_prt(acpi_irq_entry_t* entries, int max_entries);

/* Enumerate PCI devices via ACPI */
int acpi_enumerate_pci(acpi_pci_device_t* devices, int max_devices);

/* Get interrupt for PCI device */
int acpi_get_irq(acpi_pci_device_t* dev);

/* Evaluate ACPI method */
int acpi_eval_method(const char* path, const char* method);

/* Shutdown via ACPI */
void acpi_shutdown(void);

/* Get FADT */
fadt_t* acpi_get_fadt(void);

/* Check if ACPI is available */
int acpi_is_available(void);

#endif /* _ACPI_H */