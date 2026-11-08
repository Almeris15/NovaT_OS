# Project Status

NovaT_OS is an experimental x86-64 kernel. The verified development path is a custom BIOS boot image in headless QEMU. This is not yet a UEFI bootable image or a bare-metal-tested operating system.

## Verified

- `make clean && make` completes with the configured cross-compiler and produces `build/os.img`.
- The BIOS boot path enters long mode, loads the kernel, and reaches the interactive kernel shell in the local QEMU build.
- The QEMU run target selects the sibling `../qemu/build/qemu-system-x86_64` when present. Since that build lacks GTK, it runs headlessly.
- Serial boot output is available in `build/log/serial.log`; QEMU startup output is available in `build/log/qemu.log`.

This is a boot smoke test only. It does not verify general subsystem correctness.

## Present in source, not verified end-to-end

- Scheduler/context-switch code, user-mode transitions, syscall dispatch, and ELF loading.
- Copy-on-write and demand paging support.
- ATA PIO/block device, VFS/memfs, Btrfs parsing, and device-file code.
- Pipes, signal handling, and synchronization primitives.

Several subsystem initializers (including VFS, block/ATA, and syscall initialization) are not called from the normal kernel boot path. Do not treat those facilities as usable in the current booted image.

## Current limitations

- **Firmware:** The working loader is BIOS-based. There is no implemented or verified UEFI path.
- **Bare metal:** No physical machine has been validated. USB, SATA/AHCI, NVMe, ACPI, APIC, and UEFI hardware behavior are not established.
- **Timer/scheduling:** IRQ0 remains masked after a double-fault issue. Timer-driven preemption and reliable timer sleep/wakeup are unavailable.
- **Storage:** The image builder creates a raw 1.44 MiB-sized image with a project-specific BIOS layout. The booted image does not initialize ATA/VFS or mount Btrfs. `/mem` code is volatile and not a persistent root filesystem.
- **Btrfs:** Read-only parsing code exists but is experimental; it is not mounted by normal boot and has not been validated against supported standard Btrfs images.
- **User programs:** Sources and a separate Makefile live in [`../user_prog/`](../user_prog/). The root build does not package those programs into the OS image; end-to-end execution is not verified.
- **ISO:** `make iso` is not a validated boot path. The current ISO helper uses a GRUB/Multiboot recipe that is not proven compatible with this kernel.
- **Toolchain:** The Makefiles still use a developer-specific cross-compiler path.

## Build and run

```bash
make clean && make
make run
```

For serial diagnostics, use `make run-serial`. See the [quick start](QUICK_START.md) and [deployment limitations](DEPLOYMENT.md). Do not write the current image to a physical disk or repartition a machine.

## Forward plan

The end goal and acceptance criteria are in [ROADMAP.md](ROADMAP.md). The immediate work is to freeze the QEMU BIOS baseline, define a portable boot contract and firmware memory map, then add a separately validated UEFI path. Bare-metal work starts only after firmware, memory, interrupt, and required-device paths have VM coverage.
