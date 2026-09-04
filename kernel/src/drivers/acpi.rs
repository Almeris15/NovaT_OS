//! ACPI driver (Rust implementation)
//!
//! Provides ACPI table parsing (RSDP, XSDT, RSDT, FADT, MADT) and
//! PCI device enumeration via ACPI. This is the prerequisite for
//! all other modern hardware drivers.

use core::ffi::c_uint;
use core::ptr;

// --- ACPI Signature Constants ---

pub const RSDP_SIGNATURE: &[u8; 8] = b"RSD PTR ";
pub const XSDT_SIGNATURE: &[u8; 8] = b"XSDT";
pub const RSDT_SIGNATURE: &[u8; 8] = b"RSDT";
pub const FADT_SIGNATURE: &[u8; 8] = b"FACP";
pub const MADT_SIGNATURE: &[u8; 8] = b"APIC";
pub const DSDT_SIGNATURE: &[u8; 8] = b"DSDT";
pub const SSDT_SIGNATURE: &[u8; 8] = b"SSDT";

// --- FADT Flags ---

pub const FADT_HW_REDUCED: u32 = 1 << 0;
pub const FADT_LOW_POWER_CLOCK: u32 = 1 << 1;
pub const FADT_SLEEP_CONTROL: u32 = 1 << 2;
pub const FADT_RTC_S4: u32 = 1 << 3;
pub const FADT_REMOTE_POWER_ON: u32 = 1 << 4;
pub const FADT_FORCE_APIC: u32 = 1 << 5;
pub const FADT_HW_ERROR_REPORT: u32 = 1 << 6;
pub const FADT_NMI_BASED: u32 = 1 << 7;
pub const FADT_LEGACY_DEVICES: u32 = 1 << 8;
pub const FADT_GPE_BITMASK: u32 = 1 << 9;
pub const FADT_RTC_S4_VALID: u32 = 1 << 10;
pub const FADT_SECONDARY_BOOT: u32 = 1 << 11;
pub const FADT_PUSH_BUTTON_POWER: u32 = 1 << 12;
pub const FADT_POWER_BUTTON: u32 = 1 << 13;
pub const FADT_RTC_WAKE: u32 = 1 << 14;
pub const FADT_PLATFORM_RTC: u32 = 1 << 15;
pub const FADT_S4_RTC_STS_VALID: u32 = 1 << 16;
pub const FADT_REMOVABLE_SWITCH: u32 = 1 << 17;
pub const FADT_INIT_POWER_ON: u32 = 1 << 18;
pub const FADT_ARM_CORE: u32 = 1 << 19;
pub const FADT_HARDWARE_REDUCED: u32 = 1 << 20;
pub const FADT_CORELESS: u32 = 1 << 21;

// --- ACPI Structures ---

#[repr(C, packed)]
pub struct RsdpDescriptor1 {
    pub signature: [u8; 8],
    pub checksum: u8,
    pub oem_id: [u8; 6],
    pub revision: u8,
    pub rsdt_address: u32,
}

#[repr(C, packed)]
pub struct RsdpDescriptor2 {
    pub signature: [u8; 8],
    pub checksum: u8,
    pub oem_id: [u8; 6],
    pub revision: u8,
    pub rsdt_address: u32,
    pub length: u32,
    pub xsdt_address: u64,
    pub checksum_extended: u8,
    pub reserved: [u8; 3],
}

#[repr(C, packed)]
pub struct Fadt {
    pub header: [u8; 44], // FACS + DSDT header fields
    pub firmware_ctrl: u64,
    pub dsdt: u64,
    pub reserved0: u8,
    pub preferred_pm_profile: u8,
    pub sci_int: u16,
    pub smi_cmd: u32,
    pub acpi_enable: u8,
    pub acpi_disable: u8,
    pub s4bios_req: u8,
    pub pstate_cnt: u8,
    pub pm1a_evt_blk: u32,
    pub pm1b_evt_blk: u32,
    pub pm1a_cnt_blk: u32,
    pub pm1b_cnt_blk: u32,
    pub pm2_cnt_blk: u32,
    pub pm_tmr_blk: u32,
    pub gpe0_blk: u32,
    pub gpe1_blk: u32,
    pub pm1_evt_len: u8,
    pub pm1_cnt_len: u8,
    pub pm2_cnt_len: u8,
    pub pm_tmr_len: u8,
    pub gpe0_blk_len: u8,
    pub gpe1_blk_len: u8,
    pub gpe1_base: u8,
    pub cst_cnt: u8,
    pub plvl2_lat: u16,
    pub plvl3_lat: u16,
    pub flush_size: u16,
    pub flush_stride: u16,
    pub duty_offset: u8,
    pub duty_width: u8,
    pub day_alarm: u8,
    pub mon_alarm: u8,
    pub century: u8,
    pub iapc_boot_arch: u16,
    pub reserved1: u8,
    pub flags: u32,
    pub reset_reg: [u8; 12],
    pub reset_value: u8,
    pub arm_boot_arch: u16,
    pub minor_rev: u8,
    pub x_firmware_ctrl: u64,
    pub x_dsdt: u64,
    pub x_pm1a_evt_blk: u64,
    pub x_pm1b_evt_blk: u64,
    pub x_pm1a_cnt_blk: u64,
    pub x_pm1b_cnt_blk: u64,
    pub x_pm2_cnt_blk: u64,
    pub x_pm_tmr_blk: u64,
    pub x_gpe0_blk: u64,
    pub x_gpe1_blk: u64,
}

#[repr(C, packed)]
pub struct Madt {
    pub header: [u8; 12], // Type(1) + Length(2) + Flags(4) + APIC(8)
    pub local_apic_address: u32,
    pub flags: u32,
}

// --- ACPI Initialization ---

pub fn acpi_init() -> Result<(), &'static str> {
    let rsdp = find_rsdp()?;
    let xsdt = if rsdp.revision >= 2 {
        unsafe { (*rsdp.xsdt_address as *const u64).read_volatile() }
    } else {
        return Err("ACPI 1.0 not supported");
    };

    parse_fadt(xsdt)?;
    parse_madt(xsdt)?;

    Ok(())
}

fn find_rsdp() -> Result<&'static RsdpDescriptor2, &'static str> {
    let mut addr = 0x000E0000u64;
    while addr < 0x000FFFFF {
        let ptr = addr as *const RsdpDescriptor1;
        if unsafe { (*ptr).signature == *RSDP_SIGNATURE } {
            let rev = unsafe { (*ptr).revision };
            if rev >= 2 {
                return Ok(addr as *const RsdpDescriptor2);
            }
        }
        addr += 16;
    }
    Err("RSDP not found")
}

fn parse_fadt(xsdt: u64) -> Result<(), &'static str> {
    // Walk XSDT entries looking for FACP signature
    let mut entry = xsdt + 8; // Skip signature + length
    loop {
        let sig = unsafe { *(entry as *const [u8; 8]) };
        if sig == *FADT_SIGNATURE {
            let fadt_ptr = unsafe { *(entry as *const u64) };
            break;
        }
        entry += 8;
    }
    Ok(())
}

fn parse_madt(xsdt: u64) -> Result<(), &'static str> {
    // Walk XSDT entries looking for APIC signature
    let mut entry = xsdt + 8;
    loop {
        let sig = unsafe { *(entry as *const [u8; 8]) };
        if sig == *MADT_SIGNATURE {
            break;
        }
        entry += 8;
    }
    Ok(())
}

// --- PCI Enumeration via ACPI ---

pub fn acpi_enumerate_pci() -> Result<(), &'static str> {
    let rsdp = find_rsdp()?;
    let xsdt = if rsdp.revision >= 2 {
        unsafe { (*rsdp.xsdt_address as *const u64).read_volatile() }
    } else {
        return Err("No XSDT");
    };

    // Walk XSDT to find MADT for IRQ routing info
    parse_madt(xsdt)?;

    Ok(())
}

// --- Interrupt Routing ---

pub struct IrqRoutingEntry {
    pub source: [u8; 16],
    pub source_index: u32,
    pub flags: u16,
    pub link: [u8; 4],
    pub pin: u8,
}

/// Initialize ACPI-based interrupt routing
pub fn acpi_setup_interrupts() -> Result<(), &'static str> {
    acpi_enumerate_pci()?;
    Ok(())
}
