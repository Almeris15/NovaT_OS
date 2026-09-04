#![no_std]
#![feature(naked_functions)]
#![feature(abi_x86_interrupt)]
#![feature(asm_const)]
#![feature(allocator_api)]
#![feature(derive_ptr_cast)]
#![feature(core_intrinsics)]
#![feature(concat_idents)]
#![feature(alloc_error_handler)]
#![allow(incomplete_features)]

extern crate alloc;

pub mod drivers;
pub mod mm;
pub mod task;
pub mod fs;
pub mod arch;
pub mod sync;
pub mod ipc;
pub mod exec;
pub mod shell;
pub mod lib;
pub mod irq;

pub const KERNEL_BASE: usize = 0x100000;
pub const USER_BASE: usize = 0x400000;

#[panic_handler]
fn panic(_info: &core::panic::PanicInfo) -> ! {
    loop {}
}

#[alloc_error_handler]
fn alloc_error(_layout: core::alloc::Layout) -> ! {
    loop {}
}
