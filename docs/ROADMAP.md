# NovaT_OS Roadmap: Virtual Machines to Bare Metal

## End goal

Boot NovaT_OS repeatably in supported virtual machines and on at least one explicitly named x86-64 physical reference machine, without relying on a host OS once booted. The initial physical target should be a machine that can boot removable media and has a documented recovery path.

“Boots on bare metal” means a controlled, read-only first boot from removable media with serial or screen diagnostics. It does not mean broad PC compatibility, a daily-use OS, a graphical desktop, Secure Boot, or safe writes to internal disks. Add those claims only as their own support and validation work.

## Current starting point

The exercised VM paths are the project’s custom BIOS loader and a separate UEFI loader under headless QEMU. The BIOS loader uses BIOS services and a fixed-format raw image; the UEFI loader reads a FAT16 removable-media image through firmware protocols. Both transfer control to the same kernel. QEMU success does not establish compatibility with physical firmware or devices.

The kernel has scheduler, user-mode, storage, VFS, and filesystem code, but important initialization paths are not currently connected to normal boot. IRQ0 remains masked after a double-fault failure. The project is therefore at an early bring-up stage, not a feature-complete OS.

## Support policy

- Keep a known-good QEMU boot path throughout development.
- Establish and record a hardware support matrix before promising compatibility.
- Develop in disposable VM disk images. Do not write development images to a workstation disk.
- First physical tests must use removable media and must not repartition or write internal storage.
- Treat BIOS and UEFI as separate loader environments. A BIOS boot success is not a UEFI boot success.
- Mark work verified only after the acceptance criteria pass on the target firmware/device configuration.

## Milestones

### 0. Define and preserve the baseline

- **Progress (VM baseline):** `make smoke-test` clean-builds the image and validates a bounded headless SeaBIOS/`pc`/TCG/`qemu64`/128 MiB/IDE profile. The test records the QEMU version and command, requires a shell-ready serial marker, detects panic/fatal-exception output, and cleans up its QEMU process. Toolchain, assembler, QEMU, image-size, and build/output path variables are configurable. The physical reference machine and recovery procedure remain unselected and unverified.
- **Progress (BIOS boot contract):** Version-2 boot parameters carry the BIOS E820 map, kernel image/load bounds, entry point, sector count, drive, and source. The loader checks E820 coverage, EDD capacity/sector size, every read, and a kernel signature; the kernel validates the contract and allocates only enabled usable frames below its 4 GiB direct-map limit. `make bootloader-test` covers short reads, undersized disks, and a damaged signature. The clean-built image reaches the shell at 32, 64, and 128 MiB; 16 MiB does not complete scheduler bootstrap and is not a supported test profile. BIOS malformed-map injection remains untested.
- **Progress (UEFI VM profile):** A separate FAT16 removable-media image places `BOOTX64.EFI` and `kernel.bin` at documented paths. The loader normalizes UEFI descriptors, retries `ExitBootServices` with a fresh map key, and hands the same kernel version-2 contract to the kernel. `make uefi-smoke-test` reaches the shell in OVMF/TCG with 64 and 128 MiB and USB storage; `UEFI_TEST_STALE_KEY=1` tests the retry path. Secure Boot, descriptor-map mutation, and physical UEFI hardware remain untested.
- Record the exact working QEMU binary/version, machine type, firmware, CPU mode, memory, disk interface, and command line.
- Add a bounded headless smoke test that builds a clean image, runs QEMU, waits for a shell-ready serial marker, detects panic/early exit, and always stops the emulator.
- Keep separate expected profiles for legacy BIOS and UEFI rather than silently mixing their results.
- Identify the first physical reference machine (model/CPU, firmware mode, removable boot method, serial/debug options) before promising bare-metal support.
- Make compiler, assembler, QEMU, image size, and build paths configurable; remove developer-specific absolute paths from the supported workflow.

**Acceptance:** A clean checkout builds and reaches the shell in the documented BIOS QEMU profile. The test has a timeout, gives useful logs on failure, and leaves no QEMU process behind. A physical reference machine and recovery procedure are recorded.

### 1. Specify the boot contract and memory map

- Document the kernel entry contract: CPU mode, stack, registers, image placement, page tables, memory map, and boot-device information.
- Replace hard-coded usable-RAM bounds with a validated firmware-provided memory map; reserve the loader, kernel, page tables, framebuffer, and firmware regions.
- Validate image size, sector alignment, load destination bounds, disk errors, and kernel entry before jumping.
- Keep BIOS as a compatibility profile while designing the boot contract so a UEFI loader can supply equivalent information.
- Test short reads, oversized kernels, missing disks, low-memory configurations, and malformed images.

**Acceptance:** The kernel receives a checked memory map and boot parameters, refuses unsafe/out-of-range images with a visible error, and passes the baseline QEMU tests at multiple memory sizes.

### 2. Add and validate a UEFI boot path

- **Progress (QEMU OVMF):** The separate UEFI image and smoke target are implemented. The same kernel reaches the shell under both the SeaBIOS and OVMF profiles. Loader diagnostics are emitted through UEFI console output; `UEFI_TEST_STALE_KEY=1` fault-injects the first stale key so the retry is exercised.
- Add a UEFI-capable loader that reads the kernel from a documented disk/image format and supplies the same boot contract as the BIOS path.
- Use firmware memory-map services correctly and exit boot services before kernel ownership of hardware.
- Initially target QEMU OVMF with Secure Boot disabled; do not claim Secure Boot support.
- Keep the BIOS loader as a separately tested path until there is a deliberate decision to retire it.
- Test UEFI removable-media layout and document how to create it without touching host disks.

**Acceptance:** The same kernel reaches the shell in QEMU using both SeaBIOS and OVMF profiles. Loader failures are diagnosable, and UEFI memory-map handling is checked for reserved regions and map changes at exit.

### 3. Establish platform discovery and console output

- Parse ACPI tables safely and discover the local APIC, I/O APIC, timer, and PCI host bridge needed by the supported target.
- Add a boot-provided framebuffer console contract; keep serial logging available even when video setup fails.
- Enumerate PCI devices and report vendor/device IDs without assuming a specific machine layout.
- Use the UEFI GOP framebuffer in the UEFI path; keep the current VGA text console only as a legacy/diagnostic option.
- Define the initial hardware support list from evidence gathered on the chosen physical reference machine.

**Acceptance:** Both QEMU firmware profiles display or serially report a boot console, platform tables are bounds-checked, and unsupported devices are reported without hanging boot.

### 4. Make exceptions, interrupts, and timer delivery reliable

- Audit exception/IRQ stack layouts, register preservation, error-code handling, gate types, interrupt masking, and EOI behavior.
- Print exception vectors, error codes, and fault addresses over serial; preserve diagnostics through double/triple-fault investigations where possible.
- Add one interrupt controller/timer path at a time; keep IRQ0 masked until the cause is understood and delivery is repeatable.
- Test keyboard, timer, spurious interrupts, and fault paths with unrelated sources masked; then test concurrent delivery.
- Prefer an APIC-based profile for modern UEFI hardware, but retain only the controller modes that are actually validated.

**Acceptance:** Repeated timer delivery succeeds without double faults, lost input, or interrupt storms in the declared QEMU profiles. The same interrupt path is validated on the reference machine before it is enabled there.

### 5. Harden memory management for firmware-reported machines

- Build the frame allocator from the validated memory map rather than fixed low-memory assumptions.
- Reserve all boot artifacts and MMIO regions, and check every allocator/map operation for failure.
- Validate address-space permissions, user/kernel pointer boundaries, NX behavior, page-fault handling, guard pages, and stack growth.
- Exercise copy-on-write, page-table teardown, task exit, and out-of-memory paths; return a controlled failure instead of panicking where recovery is safe.
- Verify behavior at the minimum supported RAM size and with fragmented/reserved memory maps.

**Acceptance:** No user fault can corrupt kernel memory; reserved frames are never allocated; memory exhaustion is detected; repeated process/address-space creation and teardown show no corruption or unbounded leaks.

### 6. Bring up hardware needed for a usable bare-metal boot

- Select a minimum reference-device set: boot medium, serial or framebuffer console, and keyboard.
- Implement device discovery and drivers for that set. For current PCs, evaluate xHCI USB keyboard support and AHCI/NVMe storage rather than assuming PS/2 or legacy IDE compatibility.
- Keep a known-good QEMU virtual-device profile and add each virtual device as a named test profile.
- Make missing optional devices non-fatal and provide clear diagnostics; do not scan/write unknown disks automatically.
- Test cold boots, warm reboots, repeated boot-media removal/reinsertion, and firmware device-order changes on the reference machine.

**Acceptance:** The reference machine cold-boots from removable media, provides usable console/input, and does not modify internal disks. QEMU profiles continue to pass.

### 7. Wire and validate core kernel services

- Explicitly initialize the block layer, selected storage driver, VFS, filesystems, syscall entry, and device files in dependency order.
- Add boot-time checks that each subsystem reports initialized state or a clear optional/required failure.
- Fix task state transitions, yield/block/wakeup, parent/child wait, exit cleanup, and scheduler locking before enabling preemption.
- Enable timer preemption only after milestone 4 passes; test multiple tasks under interrupt/syscall load.
- Keep diagnostics/debug pauses opt-in and make the default boot proceed without a debugger.

**Acceptance:** The shell can use only services that initialized successfully; task lifecycle tests pass first cooperatively and then under preemption. The kernel continues to boot with optional storage absent.

### 8. Make user programs reproducible

- Define and document the syscall ABI, error conventions, register preservation, and user-pointer rules.
- Harden ELF validation and ensure invalid images fail the task instead of panicking the kernel.
- Connect the separate `user_prog/` build to an explicit image-install/test workflow.
- Add a serial-visible test harness for syscalls, ELF loading, arguments, fork/wait, signals, and pipes.
- Keep static linking as the initial supported application model.

**Acceptance:** A clean build produces test binaries, a generated test image contains them, and each supported test reports a deterministic result when launched from the shell in QEMU. Bare-metal execution follows only after VM tests pass.

### 9. Add persistent storage safely

- Keep the current Btrfs reader experimental until it handles standard on-disk locations, checksums, and supported feature flags correctly.
- Choose a limited writable filesystem or purpose-built format rather than attempting Btrfs writes first.
- Add image creation/population tools, flush ordering, corruption detection, and a documented recovery strategy.
- Validate create/read/update/reboot cycles and power-loss-like interruption in disposable VM images.
- Keep physical-media writes disabled until all VM corruption and recovery tests pass.

**Acceptance:** Files written in QEMU remain correct after reboot; unsupported/corrupt formats fail safely; interrupted updates have a defined recovery result.

### 10. Run a staged compatibility and bare-metal program

- Test a matrix of QEMU firmware (SeaBIOS/OVMF), machine types (initially `pc` and `q35`), CPU modes (TCG and KVM when available), memory sizes, and documented storage/input devices.
- Add another VM product only after its boot firmware and device profile are configured and tested.
- Begin physical testing on the selected reference machine using removable media, read-only boot, serial logging, and a recovery plan.
- Record firmware version/settings, connected devices, pass/fail logs, and known limitations for every physical test.
- Expand the reference list one machine at a time; never infer generic x86 PC support from one device.

**Acceptance:** Release notes state exact tested VM/firmware and physical-machine combinations. Each listed configuration passes cold-boot, console/input, memory, and shutdown/reboot checks without touching internal storage.

## Defer until the core boot goal is met

- Secure Boot signing and key management.
- SMP, networking, graphics acceleration, audio, USB device classes beyond required input, and general-purpose peripheral support.
- Writable Btrfs, snapshots, compression, swapping, dynamic linking, and broad POSIX compatibility.
- Performance claims without repeatable benchmarks.

These features may be valuable later, but do not replace the required boot, firmware, memory-map, interrupt, and hardware-validation work.
