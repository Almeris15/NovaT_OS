# Project Status

NovaT_OS is an experimental x86-64 kernel. Separate BIOS and UEFI images reach the shell in headless QEMU. Neither path has been tested on physical hardware.

## Verified

- `make smoke-test` performs a clean build and reaches the shell-ready serial marker in a bounded headless QEMU run.
- The recorded baseline profile is SeaBIOS, `pc`, TCG, `qemu64`, 128 MiB RAM, and an IDE raw disk. The local emulator used for verification was QEMU 11.1.50 (v11.1.0-3704-g71f25c7541).
- Compiler, assembler, QEMU, image size, and build/output paths can be configured through Make variables.
- Serial and QEMU smoke-test logs are written under `$(BUILD_DIR)/log/` (default: `build/log/`).
- The BIOS loader supplies a validated E820 map and versioned boot contract. The allocator uses firmware-reported usable frames in its mapped 1 MiB–4 GiB range; BIOS VM shell boot passes at 32, 64, and 128 MiB.
- `make bootloader-test` passes short-read, insufficient-capacity, and corrupted-kernel-signature rejection cases.
- `make uefi-smoke-test` builds a FAT16 removable-media image and validates the firmware map before reaching the shell in QEMU 11.1.50 with OVMF, TCG, `qemu64`, and USB storage at 64 and 128 MiB RAM.
- The UEFI loader supplies the shared version-2 boot contract, uses UEFI file and memory-map services, and retries `ExitBootServices` with a fresh map key.

This is a boot smoke test only. It does not verify general subsystem correctness.

The VM portion of Roadmap Milestone 0 and the BIOS/UEFI VM boot paths in Milestones 1 and 2 are implemented. Stale-key fault injection and malformed-map tests remain open. The physical-reference-machine and recovery-procedure requirement remains open because no target hardware has been selected or tested.

## Present in source, not verified end-to-end

- Scheduler/context-switch code, user-mode transitions, syscall dispatch, and ELF loading.
- Copy-on-write and demand paging support.
- ATA PIO/block device, VFS/memfs, Btrfs parsing, and device-file code.
- Pipes, signal handling, and synchronization primitives.

Several subsystem initializers (including VFS, block/ATA, and syscall initialization) are not called from the normal kernel boot path. Do not treat those facilities as usable in the current booted image.

## Current limitations

- **Firmware:** BIOS and UEFI are verified in QEMU only. OVMF was tested with Secure Boot disabled; no physical UEFI/USB firmware is verified.
- **Bare metal:** No physical machine has been validated. USB, SATA/AHCI, NVMe, ACPI, APIC, and UEFI hardware behavior are not established.
- **Timer/scheduling:** IRQ0 remains masked after a double-fault issue. Timer-driven preemption and reliable timer sleep/wakeup are unavailable.
- **Minimum VM memory:** The BIOS profile reaches the scheduler but not the shell at 16 MiB; its tested minimum is 32 MiB. The OVMF UEFI profile has been tested at 64 and 128 MiB.
- **Storage:** The image builder creates a raw 1.44 MiB-sized image with a project-specific BIOS layout. The booted image does not initialize ATA/VFS or mount Btrfs. `/mem` code is volatile and not a persistent root filesystem.
- **Btrfs:** Read-only parsing code exists but is experimental; it is not mounted by normal boot and has not been validated against supported standard Btrfs images.
- **User programs:** Sources and a separate Makefile live in [`../user_prog/`](../user_prog/). The root build does not package those programs into the OS image; end-to-end execution is not verified.
- **ISO:** `make iso` is not a validated boot path. The current ISO helper uses a GRUB/Multiboot recipe that is not proven compatible with this kernel.
- **Toolchain:** The default build uses host GNU tools. A suitable cross-toolchain can be selected with `CROSS_COMPILE` or individual tool variables.
- **Boot contract:** BIOS disk/signature rejection and normal BIOS/UEFI memory-map handoffs have QEMU coverage. Malformed BIOS/UEFI map injection remains untested. `UEFI_TEST_STALE_KEY=1` exercises a stale-key retry in the OVMF smoke test.

## Build and run

```bash
make clean && make
make run
```

For serial diagnostics, use `make run-serial`. See the [quick start](QUICK_START.md) and [deployment limitations](DEPLOYMENT.md). Do not write the current image to a physical disk or repartition a machine.

## Forward plan

The end goal and acceptance criteria are in [ROADMAP.md](ROADMAP.md). The BIOS and UEFI QEMU boot paths are implemented. The next roadmap work is platform discovery and console contracts, alongside malformed-map and stale-key fault injection. Bare-metal work starts only after firmware, memory, interrupt, and required-device paths have VM coverage and a physical reference machine has been selected.
