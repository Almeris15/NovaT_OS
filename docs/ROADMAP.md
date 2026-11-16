# NovaT_OS Roadmap: Virtual Machines to Bare Metal

**Last updated:** November 16, 2026

## End goal

Boot NovaT_OS repeatably in supported virtual machines and on at least one explicitly named x86-64 physical reference machine, without relying on a host OS once booted. The initial physical target should be a machine that can boot removable media and has a documented recovery path.

“Boots on bare metal” means a controlled, read-only first boot from removable media with serial or screen diagnostics. It does not mean broad PC compatibility, a daily-use OS, a graphical desktop, Secure Boot, or safe writes to internal disks. Add those claims only as their own support and validation work.

## Current starting point

As of this revision, the custom BIOS and separate UEFI loaders both reach the kernel
shell in their documented QEMU profiles. The full normal boot initializes VFS,
syscall dispatch, block/cache and ATA layers, registers Btrfs, and mounts DevFS and
MemFS; Btrfs is not mounted as root, and disk-backed filesystem I/O is not covered by
the release tests.

The PIT is programmed at about 100 Hz. IRQ0 remains masked during early
initialization and is unmasked when the scheduler starts. Timer-driven scheduling is
exercised in QEMU, but scheduler fairness, timer-based sleep/wakeup, and general
kernel-task context switching are not established. `make test` separately verifies
the embedded ring-3 hello path, fork/CoW isolation, demand paging, a pipe transfer,
and self-sent signal delivery/return. None of these VM results establishes physical
hardware compatibility.

## Support policy

- Keep a known-good QEMU boot path throughout development.
- Establish and record a hardware support matrix before promising compatibility.
- Develop in disposable VM disk images. Do not write development images to a workstation disk.
- First physical tests must use removable media and must not repartition or write internal storage.
- Treat BIOS and UEFI as separate loader environments. A BIOS boot success is not a UEFI boot success.
- Mark work verified only after the acceptance criteria pass on the target firmware/device configuration.

## Milestones

### 0. Define and preserve the baseline

- **State: VM baseline established; physical reference target not selected.**
- **Progress (VM baseline):** `make smoke-test` clean-builds the BIOS image and validates the bounded headless QEMU profile (SeaBIOS, `pc`, TCG, `qemu64`, 128 MiB, IDE raw disk). It requires a shell-ready serial marker, detects fatal boot output, and cleans up QEMU. The physical reference machine and recovery procedure remain unselected and unverified.
- **Progress (BIOS boot contract):** Version-2 boot parameters carry the BIOS E820 map, kernel image/load bounds, entry point, sector count, drive, and source. The loader checks E820 coverage, EDD capacity/sector size, every read, and a kernel signature; the kernel validates the contract and allocates only enabled usable frames below its 4 GiB direct-map limit. `make bootloader-test` covers short reads, undersized disks, and a damaged signature. The clean-built image reaches the shell at 32, 64, and 128 MiB; 16 MiB does not complete scheduler bootstrap and is not a supported test profile. BIOS malformed-map injection remains untested.
- **Progress (UEFI VM profile):** A separate FAT16 removable-media image places `BOOTX64.EFI` and `kernel.bin` at documented paths. The loader normalizes UEFI descriptors, retries `ExitBootServices` with a fresh map key, and hands the same kernel version-2 contract to the kernel. `make uefi-smoke-test` reaches the shell in OVMF/TCG with 64 and 128 MiB and USB storage; `UEFI_TEST_STALE_KEY=1` tests the retry path. Secure Boot, descriptor-map mutation, and physical UEFI hardware remain untested.
- Continue recording exact QEMU binary/version and profile details with test results.
- Select and document a physical reference machine and recovery procedure before making bare-metal claims.

**Acceptance:** The current VM baseline remains reproducible; physical-target selection is a remaining requirement for this milestone.

### 1. Specify the boot contract and memory map

**State: Partially complete.** The version-2 boot contract and normalized BIOS/UEFI
memory-map handoff are implemented. Malformed-map and reserved-region edge cases
remain to be established.

- Keep the kernel-entry contract, image bounds, and boot-device fields synchronized across both loaders and the kernel.
- Continue validating usable/reserved memory ranges and the allocator's fixed 4 GiB physical-address ceiling.
- Extend fault-injection for malformed E820/UEFI maps, reserved regions, oversized images, and low-memory profiles; current BIOS bootloader tests cover short reads, undersized disks, and invalid signatures.
- Keep BIOS and UEFI as separately tested profiles.

**Acceptance:** The kernel receives a checked memory map and boot parameters, refuses unsafe/out-of-range images with a visible error, and passes the baseline QEMU tests at multiple memory sizes.

### 2. Add and validate a UEFI boot path

**State: QEMU OVMF path implemented and smoke-tested; physical UEFI remains unverified.**

- **Progress (QEMU OVMF):** The separate UEFI image and smoke target are implemented. The same kernel reaches the shell under both the SeaBIOS and OVMF profiles. Loader diagnostics are emitted through UEFI console output; `UEFI_TEST_STALE_KEY=1` fault-injects the first stale key so the retry is exercised.
- Keep BIOS and UEFI as separately tested loader paths.
- Continue validating descriptor-map edge cases and loader failures; do not claim Secure Boot support.
- Validate the removable-media image on the selected physical reference target before claiming hardware support.

**Acceptance:** The same kernel reaches the shell in QEMU using both SeaBIOS and OVMF profiles. Loader failures are diagnosable, and UEFI memory-map handling is checked for reserved regions and map changes at exit.

### 3. Establish platform discovery and console output

**State: Partial.** Serial and VGA text output are used on the tested paths; ACPI and
PCI source exists, but broad platform discovery and physical-device behavior are not
validated.

- Parse ACPI tables safely and discover the local APIC, I/O APIC, timer, and PCI host bridge needed by the supported target.
- Add a boot-provided framebuffer console contract; keep serial logging available even when video setup fails.
- Enumerate PCI devices and report vendor/device IDs without assuming a specific machine layout.
- Use the UEFI GOP framebuffer in the UEFI path; keep the current VGA text console only as a legacy/diagnostic option.
- Define the initial hardware support list from evidence gathered on the chosen physical reference machine.

**Acceptance:** Both QEMU firmware profiles display or serially report a boot console, platform tables are bounds-checked, and unsupported devices are reported without hanging boot.

### 4. Make exceptions, interrupts, and timer delivery reliable

**State: Partial.** IRQ0 is unmasked at scheduler start and drives timer scheduling
in QEMU. The broader interrupt/context-switch paths are not yet established.

- Audit exception/IRQ stack layouts, register preservation, error-code handling, gate types, interrupt masking, and EOI behavior.
- Print exception vectors, error codes, and fault addresses over serial; preserve diagnostics through double/triple-fault investigations where possible.
- Keep IRQs masked during early initialization and unmask only after handlers and task stacks are ready; audit the current timer path before expanding its claims.
- Test keyboard, timer, spurious interrupts, and fault paths with unrelated sources masked; IRQ1 is unmasked at scheduler start, but keyboard delivery remains unverified.
- Prefer an APIC-based profile for modern UEFI hardware, but retain only the controller modes that are actually validated.

**Acceptance:** Repeated timer delivery succeeds without double faults, lost input, or interrupt storms in the declared QEMU profiles. The same interrupt path is validated on the reference machine before it is enabled there.

### 5. Harden memory management for firmware-reported machines

**State: Partial.** The allocator uses the checked firmware map, reserves
non-usable regions, boot artifacts, and APIC MMIO windows, and rejects invalid,
reserved, or duplicate frame frees. User address spaces isolate owned pages,
restrict demand allocation to declared stack bounds, and release owned/shared pages
and page-table frames during teardown. Docker `make smoke-test` and `make test`
pass; the user-mode test exercises stack growth, guard-page rejection, and 16
repeated fork/wait teardown cycles, plus anonymous mmap zero-fill/release.
Malformed-map injection, OOM recovery, and long-duration address-space stress
remain unverified.

- Build the frame allocator from the validated memory map rather than fixed low-memory assumptions.
- Reserve all boot artifacts and MMIO regions, and check every allocator/map operation for failure.
- Validate address-space permissions, user/kernel pointer boundaries, NX behavior, page-fault handling, guard pages, and stack growth.
- Exercise copy-on-write, page-table teardown, task exit, and out-of-memory paths; return a controlled failure instead of panicking where recovery is safe.
- Verify behavior at the minimum supported RAM size and with fragmented/reserved memory maps.

**Acceptance:** No user fault can corrupt kernel memory; reserved frames are never allocated; memory exhaustion is detected; repeated process/address-space creation and teardown show no corruption or unbounded leaks.

### 6. Bring up hardware needed for a usable bare-metal boot

**State: Not started on physical hardware.** ATA is initialized and registered in
normal boot, but disk I/O and DMA are not release-test coverage; keyboard IRQ1 is
unmasked at scheduler start, but keyboard input is not yet verified.

- Select a minimum reference-device set: boot medium, serial or framebuffer console, and keyboard.
- Implement device discovery and drivers for that set. For current PCs, evaluate xHCI USB keyboard support and AHCI/NVMe storage rather than assuming PS/2 or legacy IDE compatibility.
- Keep a known-good QEMU virtual-device profile and add each virtual device as a named test profile.
- Make missing optional devices non-fatal and provide clear diagnostics; do not scan/write unknown disks automatically.
- Test cold boots, warm reboots, repeated boot-media removal/reinsertion, and firmware device-order changes on the reference machine.

**Acceptance:** The reference machine cold-boots from removable media, provides usable console/input, and does not modify internal disks. QEMU profiles continue to pass.

### 7. Wire and validate core kernel services

- **Progress:** Full normal boot initializes the block/cache and ATA layers, VFS,
  syscall entry, Btrfs registration, DevFS, and MemFS. Btrfs is not mounted as root;
  disk-backed VFS operations are not verified.
- Add boot-time checks that each subsystem reports initialized state or a clear optional/required failure.
- Audit task state transitions, yield/block/wakeup, parent/child wait, exit cleanup, and scheduler locking. Timer-driven scheduling is already active, but `task_sleep_ms()` currently ignores its duration and does not schedule a timer wake.
- Expand timer/task stress tests only after interrupt-frame and kernel-task context handling are validated.
- Keep diagnostics/debug pauses opt-in and make the default boot proceed without a debugger.

**Acceptance:** The shell can use only services that initialized successfully; task lifecycle tests pass first cooperatively and then under preemption. The kernel continues to boot with optional storage absent.

### 8. Make user programs reproducible

**State: Partial.** The embedded hello is tested end-to-end by `make test`; standalone
programs are built separately and are not packaged into the OS image or verified as
shell-launched binaries.

- Define and document the syscall ABI, error conventions, register preservation, and user-pointer rules.
- Keep validating the syscall ABI as new calls are added; `make test` now exercises all six arguments through anonymous `SYS_MMAP`, but file-backed mapping and most other multi-argument calls remain unverified.
- Harden ELF validation and ensure invalid images fail the task instead of panicking the kernel.
- Connect the separate `user_prog/` build to an explicit image-install/test workflow.
- Retain the serial-visible integration assertions for ring-3 ELF entry, syscalls,
  fork/wait, CoW, demand paging, signals, and pipes; add separate launch tests for
  arguments and standalone binaries.
- Keep static linking as the initial supported application model.

**Acceptance:** A clean build produces test binaries, a generated test image contains them, and each supported test reports a deterministic result when launched from the shell in QEMU. Bare-metal execution follows only after VM tests pass.

### 9. Add persistent storage safely

**State: Not verified.** Btrfs registers with VFS but is not mounted as root; its
Phase 1 write tracking is in-memory and is not durable.

- Keep the current Btrfs reader experimental until it handles standard on-disk locations, checksums, and supported feature flags correctly.
- Choose a limited writable filesystem or purpose-built format rather than attempting Btrfs writes first.
- Add image creation/population tools, flush ordering, corruption detection, and a documented recovery strategy.
- Validate create/read/update/reboot cycles and power-loss-like interruption in disposable VM images.
- Keep physical-media writes disabled until all VM corruption and recovery tests pass.

**Acceptance:** Files written in QEMU remain correct after reboot; unsupported/corrupt formats fail safely; interrupted updates have a defined recovery result.

### 10. Run a staged compatibility and bare-metal program

**State: Not started.** Current evidence is QEMU-only; no physical reference machine
has been selected or tested.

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

## Revision History

| Date | Changes |
| ---- | ------- |
| 2026-11-15 | Reconciled the starting point and milestone progress with current BIOS/UEFI QEMU tests, timer/scheduler behavior, user-mode integration coverage, the syscall argument-forwarding gap, and the unmounted Btrfs state. |
| 2026-11-16 | Recorded firmware-backed allocator reservations, stack-bounded demand paging, address-space teardown, and Docker BIOS/user-mode test results for Milestone 5. |
