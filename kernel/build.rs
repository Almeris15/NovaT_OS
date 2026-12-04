use std::env;
use std::path::PathBuf;
use std::process::Command;

fn main() {
    // Tell cargo to re-run if headers change
    println!("cargo:rerun-if-changed=include");
    println!("cargo:rerun-if-changed=../arch/x86_64");
    println!("cargo:rerun-if-changed=boot");

    let out_dir = PathBuf::from(env::var("OUT_DIR").unwrap());

    // List of C headers to bind (paths relative to kernel/ directory)
    let headers = [
        "include/kernel.h",
        "include/types.h",
        "include/drivers/pci.h",
        "include/drivers/block.h",
        "include/drivers/serial.h",
        "include/drivers/ata.h",
        "include/drivers/acpi.h",
        "include/drivers/nvme.h",
        "include/drivers/xhci.h",
        "boot/boot_contract.h",
        "include/mm/vmm.h",
        "include/mm/paging.h",
        "include/mm/heap.h",
        "include/mm/cow.h",
        "include/task/task.h",
        "include/task/scheduler.h",
        "include/task/sync.h",
        "include/task/signal.h",
        "include/task/pipe.h",
        "include/task/ipc.h",
        "include/task/capability.h",
        "include/capability/capability.h",
        "include/arch/x86_64/cpuid.h",
        "include/arch/x86_64/apic.h",
        "include/arch/x86_64/gdt.h",
        "include/arch/x86_64/idt.h",
        "include/arch/x86_64/tss.h",
        "include/arch/x86_64/syscall.h",
        "include/arch/x86_64/pic.h",
        "include/fs/vfs.h",
        "include/fs/btrfs.h",
        "include/fs/devfs.h",
        "include/lib/string.h",
        "include/lib/libc.h",
        "include/lib/crypto.h",
        "include/lib/debug.h",
        "include/lib/panic.h",
        "include/shell/shell.h",
        "include/shell/minimal_shell.h",
        "include/exec/elf.h",
        "include/exec/usermode.h",
    ];

    // Generate bindings using bindgen
    let bindings = bindgen::Builder::default()
        .header(headers.join(" "))
        .clang_args(&[
            "-Ikernel/include",
            "-Ikernel/mm",
            "-Ikernel/task",
            "-Ikernel/fs",
            "-Ikernel/fs/btrfs",
            "-Ikernel/drivers",
            "-Ikernel/exec",
            "-Ikernel/lib",
            "-Ikernel/init",
            "-Ikernel/arch/x86_64",
            "-Ikernel/shell",
            "-Ikernel/ipc",
            "-Ikernel/capability",
            "-Ikernel/include/arch/x86_64",
            "-std=c11",
            "-ffreestanding",
            "-fno-builtin",
            "-nostdinc",
            "-x",
            "c",
        ])
        .generate()
        .expect("Unable to generate bindings");

    // Write bindings to the output directory
    let dest_path = out_dir.join("bindings.rs");
    bindings
        .write_to_file(&dest_path)
        .expect("Couldn't write bindings!");

    // Re-run if the generated file changes (it's in OUT_DIR)
    println!("cargo:rerun-if-changed={}", dest_path.display());
}
