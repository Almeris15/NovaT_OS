pub mod acpi;
pub mod nvme;
pub mod xhci;
pub mod i915;
pub mod hda;
pub mod ata;

use core::ffi::c_char;
use core::ffi::c_int;

extern "C" {
    pub fn pci_find_device(
        class: u8,
        subclass: u8,
        bus: *mut u8,
        dev: *mut u8,
        func: *mut u8,
    ) -> c_int;

    pub fn vmm_map_page(
        page_table: *mut u64,
        virtual_addr: usize,
        physical_addr: usize,
        flags: u32,
    ) -> c_int;

    pub fn block_register(
        name: *const c_char,
        ops: *const block_ops_t,
        sector_size: u32,
    ) -> c_int;

    pub fn serial_putc(c: u8);
    pub fn serial_printf(format: *const c_char, ...) -> c_int;
}

#[repr(C)]
pub struct block_ops_t {
    pub read: usize,
    pub write: usize,
    pub sync: usize,
    pub invalidate: usize,
    pub stats: usize,
}
