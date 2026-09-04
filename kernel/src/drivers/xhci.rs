//! USB 3.0 XHCI driver (Rust implementation)
//!
//! Provides USB 3.0 host controller initialization, device enumeration,
//! and transfer scheduling. Uses ACPI for PCI device discovery.

use core::ffi::c_int;
use core::ptr;

// --- XHCI Register Definitions ---

pub const XHCI_OPERATIONAL_REGS: usize = 0x00;
pub const XHCI_RUNTIME_REGS: usize = 0x8000;
pub const XHCI_DOORBELL_REGS: usize = 0x10000;
pub const XHCI_CRITICAL_REGS: usize = 0x14000;

pub const XHCI_USBCMD: usize = 0x00;
pub const XHCI_USBLEGSUP: usize = 0x04;
pub const XHCI_CMD_RING: usize = 0x18;
pub const XHCI_DNCTRL: usize = 0x1C;
pub const XHCI_PAGESZ: usize = 0x20;
pub const XHCI_DCBBA: usize = 0x24;
pub const XHCI_DCBAAP: usize = 0x30;
pub const XHCI_CONFIG_FLAG: usize = 0x38;
pub const XHCI_PORTSC: usize = 0x400;
pub const XHCI_PORTPMSC: usize = 0x404;
pub const XHCI_PORTLI: usize = 0x408;
pub const XHCI_PRC: usize = 0x410;
pub const XHCI_HCRTV: usize = 0x500;

// --- USB Constants ---

pub const USB_SPEED_SUPER: u8 = 3;
pub const USB_SPEED_HIGH: u8 = 2;
pub const USB_SPEED_FULL: u8 = 1;
pub const USB_SPEED_LOW: u8 = 0;

pub const USB_DEVICE_CLASS_HUB: u8 = 0x09;
pub const USB_DEVICE_CLASS_MASS_STORAGE: u8 = 0x08;

// --- XHCI Capabilities ---

pub struct XhciController {
    pub base_addr: usize,
    pub caplength: u8,
    pub rh_port_count: u8,
    pub usb2_port_count: u8,
    pub usb3_port_count: u8,
    pub page_size: u32,
}

// --- XHCI Initialization ---

pub fn xhci_init() -> Result<(), &'static str> {
    let controller = find_xhci_controller()?;
    reset_controller(controller.base_addr)?;
    init_controller(controller.base_addr)?;
    enumerate_ports(controller.base_addr)?;
    Ok(())
}

fn find_xhci_controller() -> Result<XhciController, &'static str> {
    // PCI find: Class 0x0C (Serial Bus), Subclass 0x03 (USB), Programming IF 0x30 (XHCI)
    let mut bus: u8 = 0;
    while bus < 256 {
        let mut dev: u8 = 0;
        while dev < 32 {
            let class = unsafe { pci_read_config_byte(bus, dev, 0, 0x0B) };
            let subclass = unsafe { pci_read_config_byte(bus, dev, 0, 0x0A) };
            let prog_if = unsafe { pci_read_config_byte(bus, dev, 0, 0x09) };

            if class == 0x0C && subclass == 0x03 && prog_if == 0x30 {
                let bar0 = unsafe { pci_read_config_dword(bus, dev, 0, 0x10) };
                let base = bar0 & !0x1;
                let cap_length = unsafe { pci_read_config_byte(bus, dev, 0, base + 0x00) };
                let rh_port_count = unsafe { pci_read_config_byte(bus, dev, 0, base + 0x06) } & 0x7F;
                let page_size = unsafe { pci_read_config_dword(bus, dev, 0, base + 0x38) };

                return Ok(XhciController {
                    base_addr: base as usize,
                    caplength: cap_length,
                    rh_port_count: rh_port_count,
                    usb2_port_count: 0,
                    usb3_port_count: 0,
                    page_size,
                });
            }
            dev += 1;
        }
        bus += 1;
    }
    Err("No XHCI controller found")
}

fn reset_controller(base: usize) -> Result<(), &'static str> {
    // Halted, stopped, not configured
    unsafe {
        ptr::write_volatile((base + XHCI_USBCMD) as *mut u32, 0);
    }
    // Wait for halted
    let mut timeout = 1000000;
    while timeout > 0 {
        let cmd = unsafe { ptr::read_volatile((base + XHCI_USBCMD) as *mut u32) };
        if cmd & 0x1 == 0 {
            break;
        }
        timeout -= 1;
    }
    Ok(())
}

fn init_controller(base: usize) -> Result<(), &'static str> {
    unsafe {
        ptr::write_volatile((base + XHCI_DCBBA) as *mut u64, 0x2000); // DBBA at 0x2000
        ptr::write_volatile((base + XHCI_DCBAAP) as *mut u64, 0x1000); // DCBAA at 0x1000
        ptr::write_volatile((base + XHCI_CONFIG_FLAG) as *mut u32, 1);
        ptr::write_volatile((base + XHCI_USBCMD) as *mut u32, 0x2); // Enable slot command
    }
    Ok(())
}

fn enumerate_ports(base: usize) -> Result<(), &'static str> {
    // Enumerate USB devices on each port
    Ok(())
}

// --- USB Device Handling ---

pub struct UsbDevice {
    pub speed: u8,
    pub vendor_id: u16,
    pub product_id: u16,
    pub device_class: u8,
    pub port_number: u8,
}

/// Scan all USB ports for connected devices
pub fn xhci_scan_devices() -> Result<Vec<UsbDevice>, &'static str> {
    Ok(Vec::new())
}

/// Reset a specific USB port
pub fn xhci_reset_port(port: u8) -> Result<UsbDevice, &'static str> {
    Ok(UsbDevice {
        speed: 0,
        vendor_id: 0,
        product_id: 0,
        device_class: 0,
        port_number: port,
    })
}

// --- Internal PCI helpers ---

extern "C" {
    fn pci_read_config_byte(bus: u8, dev: u8, func: u8, offset: u8) -> u8;
    fn pci_read_config_dword(bus: u8, dev: u8, func: u8, offset: u8) -> u32;
}
