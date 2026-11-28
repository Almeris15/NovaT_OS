# NovaT_OS Roadmap: Virtual Machines to Bare Metal

**Last updated:** 2026-11-23

This roadmap is organized as tracks rather than a single milestone sequence. The
project now carries several committed workstreams at once (boot/platform, storage,
userland, hardware, and trust), and a linear list hides their dependencies.

Status meanings follow [STATUS_MATRIX.md](STATUS_MATRIX.md): **Implemented** means
code exists; **Initialized** means normal boot calls it; **Tested** means a named
test exercises it. “Partial” means a specific path is covered, not the subsystem.

## Scope and non-goals

NovaT_OS is an experimental x86-64 operating system written in C. Its committed goal
is to boot reproducibly in named virtual-machine profiles and on 2-3 named physical
reference machines, with a usable kernel shell, a verified storage path, a documented
static user-mode ABI, USB input/storage support, and a signed, measured boot chain.

### Committed scope

- x86-64 only; 64-bit kernel; C is the shipping implementation.
- Monolithic kernel: scheduler, VFS, syscall layer, storage stack, in-kernel drivers.
- BIOS and UEFI loaders are separate, separately release-tested profiles.
- Storage: ATA/AHCI on reference profiles; verified Btrfs read path, then writable
  Btrfs (single device, metadata and data).
- USB: xHCI host controller, hub support, HID keyboard (boot and report protocols),
  and USB mass storage (BOT/SCSI).
- Trust: UEFI Secure Boot with project-owned keys, setup-mode enrollment, documented
  recovery, and loader-side verification of the kernel image. TPM 2.0 driver
  (TIS/CRB) for PCR extend/read and randomness; measured boot records
  firmware → loader → kernel and exposes the event log over serial and shell.
- Hardware support matrix: 2-3 named machines, added one at a time.
- Read-only boot from removable media on physical machines; no writes to internal disks.
- Static user programs now; dynamic linking is a later committed milestone.
- QEMU TCG profiles: SeaBIOS `pc`, OVMF, `q35`; KVM as a named profile.

### Non-goals for this roadmap

- Linux/POSIX binary compatibility, legacy 32-bit software, or a general-purpose ABI.
- SMP, NUMA, multi-architecture ports (ARM64/RISC-V).
- Formal verification, capability-based security model, microkernel/user-space servers.
- Broad PC compatibility or unlisted machines.
- Performance claims without repeatable benchmarks; suspend/resume and power management.
- A package manager or general application ecosystem.
- TPM 1.2, remote attestation/quotes, and TPM-backed disk encryption.
- USB audio, video, and network class drivers.
- A Microsoft-signed shim or third-party CA chain.

### Deferred, but committed later

Each deferred item needs an owner, entry criteria, and acceptance tests before it is
scheduled. “Deferred” is not a synonym for “rejected,” and it is not a synonym for
“free.”

- **H3 Additional machines** — one at a time, after the initial 2-3 matrix passes.
- **U1 Dynamic linking** — after the static userland gate (U0).
- **D-NET Networking** — after P4 and H1.
- **D-GFX Graphics** — after P2/H1 and a documented GPU on a reference machine.
- **D-AUD Audio** — after P3/P4 on hardware.
- **D-BTRFS Advanced Btrfs** — compression → send/receive → snapshots → RAID →
  encryption, each only after S4 and after the previous feature is verified.

## Support policy

- Keep a known-good QEMU boot path throughout development.
- Record exact QEMU, OVMF, and toolchain versions with every test result.
- Develop in disposable VM disk images. Do not write development images to a
  workstation disk, and do not write to internal disks on physical machines.
- First physical tests use removable media and read-only boot.
- Treat BIOS and UEFI as separate loader environments. A BIOS success is not a
  UEFI success.
- Secure Boot test keys may be used in QEMU at any time. Enroll keys on a physical
  machine only after its first read-only boot is recorded and its recovery path is
  documented; keep reference firmware in setup mode until then.
- Mark work verified only after the acceptance criteria pass on the named
  firmware/device configuration.
- One source of truth for status: update `STATUS_MATRIX.md` when evidence changes;
  keep this roadmap to scope, ordering, and acceptance criteria.

## Critical path

```text
P0 → P1 → P2 → P3 → P4 → K0 → K1 → K2a/K2b → H0 → H1
```

Parallel work:

- `T0` depends only on P2 and the P1 signature field; run it in parallel with
  P3–K2. The signed image is required before H0/H1.
- `K2a` (ATA/AHCI) after K1 → unblocks `S0`; `S1`–`S4` then run alongside H0/H1.
- `K2b` (USB) after K1/P4 → required by H0/H1.
- `U0` after P2 and K1; `U1` only after the U0 gate.
- `T1`/`T2` after T0 and H0 (TPM presence is machine-dependent).
- `H2` (VM matrix) after P4; it can run earlier than physical work.
- `R0`–`R2` never gate a release.

## Release gates

| Gate | Command or check | Status | Covers |
| ---- | ---------------- | ------ | ------ |
| G0 Build | `make all` | Active | Kernel and image artifacts |
| G1 BIOS boot | `make smoke-test` | Active | SeaBIOS shell within 60 s |
| G1b Platform discovery | `make acpi-test`, `make platform-test` | Active | ACPI table validation and rejection diagnostics, LAPIC/I/O APIC reporting on the PIC fallback, PCI completeness on `pc` and `q35` |
| G1c Interrupts and timers | `make interrupt-test` | Active | Exception diagnostics, spurious IRQ7/IRQ15, keyboard end-to-end, 60 s timer stress on the PIT (`pc`) and LAPIC (`q35`) profiles |
| G2 UEFI boot | `make uefi-smoke-test` | Active | OVMF removable-media shell |
| G3 Loader faults | `make bootloader-test`, `make uefi-map-test` | Active | Short read, undersized disk, bad signature, malformed maps, oversized image, reserved overlap, low memory |
| G4 User mode | `make test` | Active | Ring 3, fork/CoW, demand paging, mmap, pipes, signals |
| G5 Storage read | `make storage-test`, `make storage-absent-test` | Active | Raw fixture read/write through ATA PIO, bus-master DMA and AHCI, multi-chunk transfers, and block-cache assertions on `pc` and `q35`; boot with storage absent. Btrfs mount is not covered yet. |
| G6 Storage durability | `make storage-crash-test` | Planned | Write, reboot, interrupted commit, corrupt image |
| G7 Hardware | Manual, logged | Planned | Per-machine boot record in `reference/HARDWARE_MATRIX.md` |
| G8 Secure Boot | `make secureboot-test` | Planned | Signed image boots; unsigned or modified kernel rejected |
| G9 Measured boot | `make measured-boot-test` | Planned | PCR values reproduce; event log complete |
| G10 USB | `make usb-test` | Active (partial) | xHCI keyboard and mass storage in QEMU and on hardware. Phase-2 baseline exists: controller bring-up, root-port enumeration/configuration, boot-protocol HID keyboard input reaching the shell, clean boot, untouched fixture. Report-protocol HID, BOT/SCSI, hotplug, and hardware remain. |

CI runs G0-G4, G1b/G1c, the active G5 storage gate, and the K2b phase-2 USB
input/enumeration baseline on every push: build and toolchain-lock check, then one job each for
`make test`, `make uefi-smoke-test`, `make uefi-map-test`, `make bootloader-test`,
`make acpi-test`, `make platform-test`, `make interrupt-test`, `make memory-test`,
`make storage-test`, and `make usb-test`. The remaining gates are added when their
targets exist.

## P — Platform and boot

### P0 — Baseline and reproducible profiles

**State:** Complete. G0–G4 run in CI on a pinned Docker image and toolchain;
every test run records its provenance. Verified 2026-11-17 in the pinned
container: `make test`, `make uefi-smoke-test`, `make bootloader-test`, and
`make toolchain-lock-check` all pass.

- [x] BIOS profile: SeaBIOS, `pc`, TCG, `qemu64`, 128 MiB, IDE raw disk; shell-ready
  serial marker within 60 s.
- [x] UEFI profile: OVMF, FAT16 removable media, `BOOTX64.EFI` and `kernel.bin` at
  documented paths.
- [x] Loader fault tests: short reads, undersized disk, invalid kernel signature.
- [x] Record QEMU/OVMF binary versions with every test result: each test target
  writes `build/log/versions.txt` with the git commit/dirty state, host kernel,
  QEMU/OVMF paths and hashes, and toolchain versions.
- [x] Add `make test`, `make uefi-smoke-test`, and `make bootloader-test` to CI,
  with logs and provenance uploaded per job.
- [x] Pin the Docker base image by digest and record the release toolchain in
  `toolchain.lock`; CI fails on drift (`make toolchain-lock-check`).

**Acceptance:** G0–G4 pass in CI on recorded versions; artifacts are retained.

### P1 — Boot contract and memory map

**State:** Complete. Contract version 3 carries the memory map, image bounds,
framebuffer record, kernel signature record, and TCG2 event-log fields. The UEFI
loader fills the framebuffer record from the current GOP mode; the BIOS loader
leaves it unavailable when no linear VBE mode is found (the VBE path landed in P2).
Fault-injected map and size cases run in CI. Verified 2026-11-18 in the pinned
container: `make bootloader-test`, `make uefi-map-test`, `make uefi-smoke-test`, and
`make smoke-test` pass, and 32/64 MiB profiles still reach the shell.

- [x] Version-2 parameters: memory map, image bounds, entry point, sector count,
  drive, source.
- [x] BIOS E820/EDD/read/signature checks; kernel-side contract validation;
  clean boot at 32, 64, and 128 MiB.
- [x] Add framebuffer info to the handoff (`boot_fb_info_t`).
- [x] Add a kernel signature record (for T0) and a TCG2 event-log pointer (for T2).
- [x] Fault-inject malformed E820/UEFI maps, reserved regions, oversized images, and
  low-memory profiles.

**Acceptance:** `make bootloader-test` plus the new map-injection cases pass;
unsafe images are rejected with a visible error. 16 MiB remains unsupported and
is rejected by the kernel with `[boot] Insufficient usable memory`.

### P2 — Dual firmware and framebuffer handoff

**State:** Complete. Both loader paths reach the shell in QEMU and drive the same
framebuffer console: the BIOS loader sets a VBE linear mode (1024x768x32 in QEMU),
the UEFI loader reports the GOP mode (1280x800x32 under OVMF), and the kernel maps
the handed-off range uncached, verifies it with a write/read self-test, and falls
back to the VGA text console if the record is missing or the mapping fails.
Verified 2026-11-18 in the pinned container: `make smoke-test`,
`make uefi-smoke-test`, `make uefi-map-test`, `make test`, and
`make bootloader-test` pass.

- [x] Separate UEFI image and `make uefi-smoke-test`; `UEFI_TEST_STALE_KEY=1`
  exercises the `ExitBootServices` retry.
- [x] The loader reserves the kernel's full memory image (file plus BSS); the build
  fails with a clear error if `__kernel_end` crosses the loader's PE image base
  (currently 16 MiB), because OVMF will not grant the overlapping range.
- [x] Map the framebuffer range from `boot_params_t.fb` in the VMM with caching
  disabled, replacing the bootloader's write-back huge pages.
- [x] Initialize `fb_console_init()` from the handoff; keep VGA text as legacy when
  the record is absent or the mapping self-test fails.
- [x] Implement the BIOS VBE mode setup so the legacy path also reports a
  framebuffer record.
- [x] Test descriptor-map mutation between `GetMemoryMap` and `ExitBootServices`
  (`UEFI_TEST_MAP_FAULT=3` mutates the map and must recover through the retry).

**Acceptance:** The same kernel boots under SeaBIOS and OVMF; the framebuffer console
works on both paths (`[fb] console ready` is a required smoke-test marker); the
stale-key and map-mutation retries pass.

### P3 — Platform discovery and console

**State:** RSDP/FADT/MADT parsing, PCI enumeration, ACPI table validation, interrupt
source overrides, TPM2/HPET discovery, and LAPIC/I/O APIC reporting are on the boot
path. Interrupt delivery still uses the PIC fallback.

- [x] RSDP/FADT/MADT lookup, MADT entry parsing, and PCI enumeration reporting.
- [x] Bounds-check and checksum ACPI tables; reject malformed fixtures with diagnostics.
- [x] Parse interrupt-source overrides and the TPM2 table.
- [x] Report LAPIC and I/O APIC addresses and timer capability; keep the PIC fallback.
- [ ] Start the hardware support list from H0 evidence (blocked on H0).

**Acceptance:** Malformed ACPI fixtures are rejected without hanging boot; the PCI
list is complete on `pc` and `q35`; LAPIC/I/O APIC addresses are reported.

### P4 — Interrupts, exceptions, and timers

**State:** All 256 IDT gates are installed with explicit gate types (DPL3 for vectors
3/4/5, IST1 for #DF, IST2 for NMI). A shared C dispatcher preserves the full register
frame, owns the PIC/APIC EOI, counts per-IRQ and spurious events, and logs
vector/error-code/CR2 diagnostics. The `pc` profile uses the PIT at 100 Hz and the
`q35` profile uses the LAPIC timer at 100 Hz with CPUID/calibration fallback to the
PIT. `make interrupt-test` injects PS/2 scancodes and holds a 60 s timer stress window
on both profiles.

- [x] IRQ0 installed before scheduler start; IRQ1 installed and unmasked.
- [x] Audit gate types, interrupt stacks, register preservation, error codes, and EOI.
- [x] Print vector, error code, and CR2 over serial; survive recoverable faults.
- [x] Keyboard end-to-end release test: inject scancodes, verify shell echo.
- [x] Handle spurious IRQ7/IRQ15 without storms.
- [x] APIC timer profile on `q35`, with the PIT profile retained as fallback.

**Acceptance:** 60 s timer stress without a double fault; the keyboard test passes;
spurious IRQs are logged, not fatal; exception diagnostics are visible on serial.

## K — Kernel core

### K0 — Memory management hardening

**State:** Firmware-backed allocator, controlled OOM handling, NX/W^X enforcement,
and SMEP are implemented. The fault-injection suite is a release gate
(`make memory-test`); SMAP remains deferred.

- [x] Allocate only enabled usable frames; reserve boot artifacts and MMIO regions;
  enforce the 4 GiB physical ceiling.
- [x] User/kernel isolation, guard page, 8 MiB stack bound, and 16 repeated
  fork/wait teardown cycles.
- [x] Anonymous mmap zero-fill and release.
- [x] Fault-injection suite: guard page, unmapped user read, kernel pointer supplied
  by user, NX violation, duplicate munmap, duplicate/reserved/invalid frame free,
  and double free (`user_prog/mtest.c`, `kernel/mm/memtest.c`).
- [x] Controlled OOM failure: `oom_check_frames()` returns `OOM_OK`/`OOM_NOFRAMES`
  and the page-fault handler delivers SIGBUS instead of panicking.
- [x] NX/W^X enforcement audit: mmap, mprotect and the ELF loader reject
  writable+executable regions; anonymous RW mappings carry the NX bit.
- [x] SMEP enabled when CPUID reports support; SMAP deferred until a
  `stac`/`clac` user-copy layer exists (`kernel/mm/vmm.c`).

**Acceptance:** `make memory-test` passes; OOM reaches the caller as a fault rather
than a panic; invalid user faults never panic the kernel.

### K1 — Scheduler and core services

**State:** Complete for the documented QEMU profiles. Scheduler timing, preemption,
storage-absent boot, and the 60-second scheduler stress profile pass.

- [x] Deadline-based `task_sleep_ms()` with a timer wake.
- [x] Fairness audit and preemption tests across priorities.
- [x] Task state, wait/wakeup, exit cleanup, and scheduler-lock audit.
- [x] Boot-time subsystem status report: required, optional, or failed.
- [x] Boot and remain usable with storage absent.
- [x] Long-run scheduler stress after P4 is stable.

**Acceptance:** `make test`, `make scheduler-test`, and `make storage-absent-test`
pass; the scheduler test also passes with `SCHEDULER_STRESS_SECONDS=60`.

### K2a — ATA and AHCI

**State:** Complete for the `pc` (ATA PIO and bus-master DMA) and `q35` (AHCI)
QEMU profiles. Both transports are probed at boot, register their drives with the
block layer, and are exercised by `make storage-test`; NVMe remains out of the
committed storage path.

- [x] ATA PIO read/write verification against a fixture image.
- [x] Bus-master DMA verification.
- [x] AHCI driver and `q35` profile.
- [x] Block-cache read/write assertions.

**Acceptance:** `make storage-test` writes and re-reads the scratch region through
both transports, verifies on the host that the read-only fixture sectors are
unchanged, exercises transfers larger than one 256-sector command, and asserts
cache hit/invalidate/writeback/eviction semantics on `pc` and `q35`;
`make storage-absent-test` still reaches the shell. NVMe remains out of the
committed storage path until the S-track Btrfs work needs it.

### K2b — USB

**State:** Phase 3 complete in QEMU: the kernel resets the xHCI controller, runs
the command and event rings, resets root ports, and enumerates attached devices
through `SET_CONFIGURATION` (device and configuration descriptors). Hubs are
configured and their downstream ports scanned, including the transaction
translator for full/low-speed children of a high-speed hub. A boot-protocol HID
keyboard is switched to boot mode and can also use report protocol after its
report descriptor is parsed; its interrupt-IN endpoint is armed with one polled
transfer and reports are translated into the shared keyboard ring. A BOT/SCSI
mass-storage device is registered with the block layer as `usb0`, `usb1`, ...,
and supports read, write, capacity, and synchronize-cache commands. `make
usb-test` boots `q35` with `qemu-xhci`, a USB 2.0 hub, a USB keyboard behind
that hub, and a USB mass-storage fixture under `-nodefaults`, so the USB
keyboard is the only input source. It requires the controller, hub, report
protocol, and BOT/SCSI paths to pass, injects `help`, hot-unplugs and re-plugs
both the disk and the keyboard, types `help` again, and verifies the fixture is
otherwise byte-identical. Physical controllers, isochronous/audio/video/
network classes, and more than one hub tier in a physical topology remain
untested.

- [x] Phase 0: PCI probe and a `make usb-test` boot baseline.
- [x] xHCI initialization: command/event rings, TRBs, port reset, device enumeration.
- [x] HID keyboard boot protocol (phase 2): boot-mode request, interrupt-IN endpoint, report translation, shell input.
- [x] HID keyboard report protocol: report-descriptor parsing, numbered-report layout, report-protocol setup with boot fallback.
- [x] Hub support: hub descriptor, port power/enable/reset, downstream enumeration, transaction translator for full/low-speed children.
- [x] USB mass storage (BOT/SCSI): CBW/CSW, INQUIRY, TEST UNIT READY with unit-attention retry, READ CAPACITY, READ/WRITE(10), SYNCHRONIZE CACHE, block registration.
- [x] `q35` + `qemu-xhci` boot profile with keyboard and mass-storage fixture.
- [x] Hotplug test: root-port disk unplug/replug and hub-attached keyboard unplug/replug through the QEMU monitor.

**Acceptance:** Planned G10 passes in QEMU; H0/H1 physical USB validation remains
open.

## S — Storage

### S0 — Btrfs read path

**State:** Btrfs is registered with VFS but not mounted; tree code is read-only;
Btrfs reads are unverified even though the ATA/AHCI block path beneath them is
covered by `make storage-test`.

- [ ] Fixture image generator with known files and metadata.
- [ ] Mount read-only at `/` (or `/disk`), validate the superblock, reject
  unsupported feature flags.
- [ ] Verify metadata and data checksums (BLAKE2b exists in `kernel/lib/crypto.c`).
- [ ] Shell assertions: `ls`, `cat`, `stat`.
- [ ] Corrupt or unsupported images fail safely with diagnostics.

**Acceptance:** A Btrfs fixture mounts read-only, `ls`/`cat`/`stat` succeed, and a
corrupt fixture is rejected without panic. The raw transport path beneath it is
already covered by G5 (`make storage-test`).

### S1 — On-disk transactions

**State:** `btrfs_trans.c` has an in-memory WAL and extent bitmap; nothing is persisted.

- [ ] Persist the WAL (log tree or dedicated journal) and replay it on mount.
- [ ] Crash-injection harness: truncate writes, drop flushes, interrupt commits.
- [ ] Abort and rollback path.

**Acceptance:** An injected crash yields the pre-commit state; replay converges
without corruption.

### S2 — Tree mutation

**State:** Tree search and iteration only; no insert, delete, split, or merge.

- [ ] Item insert/delete and node split/merge.
- [ ] Inode and directory item updates.
- [ ] Persist extent allocation and free; update generation and root pointers.

**Acceptance:** create/rename/unlink survive remount in a disposable image.

### S3 — Data path

**State:** The write path is Phase 1 in-memory CoW; no data reaches disk.

- [ ] Data-block allocation and checksums on write.
- [ ] `fsync`/`sync` flush ordering; superblock commit and root swap.
- [ ] create, append, and truncate.

**Acceptance:** Written files survive reboot; the fsync ordering test passes.

### S4 — Durability

**State:** Not started.

- [ ] create/read/update/reboot cycle.
- [ ] Power-loss-like interruption matrix.
- [ ] Corruption detection and a documented recovery strategy.
- [ ] Keep physical-media writes disabled until this gate passes.

**Acceptance:** Planned G6 passes; recovery behavior is defined for every injected
failure.

## U — Userland

### U0 — Static user model

**State:** The embedded hello is tested; standalone binaries are not packaged or
launched from disk.

- [ ] Publish the syscall ABI: numbers, error conventions, register preservation,
  user-pointer rules. All six arguments are exercised through anonymous mmap;
  file-backed mmap is not.
- [ ] Invalid ELF images terminate the task, not the kernel.
- [ ] Install `user_prog/` binaries into a test image.
- [ ] Shell `exec` with argv/env.
- [ ] A deterministic launch test per packaged binary.

**Acceptance:** A clean build produces a test image containing the binaries; every
launch test reports a deterministic result from the shell.

### U1 — Dynamic linking (deferred start)

**State:** Deferred; `user_prog/ldso` and `test_dlopen.c` exist as experiments only.

- [ ] ET_DYN loader, dynamic sections, and relocations.
- [ ] mmap MAP_SHARED, mprotect, munmap.
- [ ] ld.so integration and a dlopen test.

**Acceptance:** A dynamically linked hello runs; static remains the default and the
release model.

## H — Hardware compatibility

### H0 — First reference machine

**State:** No physical machine selected or tested.

- [ ] Select the first machine; document recovery path and firmware settings.
- [ ] Removable-media, read-only boot with serial or screen diagnostics.
- [ ] Required input (USB keyboard via K2b or PS/2) and storage (AHCI via K2a).
- [ ] Verify that no internal disk is written.
- [ ] Record firmware version, devices, logs, and known limitations.

**Acceptance:** Cold boot, console/input, and no internal writes; a row is added to
`reference/HARDWARE_MATRIX.md`.

### H1 — Support matrix (2-3 machines)

**State:** Not started.

- [ ] Add machine 2, then machine 3, one at a time.
- [ ] Cold boot, warm reboot, media reinsertion, and firmware device-order changes.
- [ ] Update the hardware matrix and release notes per machine.

**Acceptance:** Every listed machine passes the H0 checklist. No broad PC
compatibility is inferred from the matrix.

### H2 — VM matrix

**State:** BIOS `pc` and OVMF profiles exist; `q35`, KVM, and `swtpm` profiles do not.

- [ ] `q35` profile with AHCI and xHCI.
- [ ] KVM profile when available.
- [ ] `swtpm` profile for T1/T2.
- [ ] Additional memory sizes; a second VM product only after its firmware and
  device profile are configured and tested.

**Acceptance:** Every named profile is documented and repeatable; CI runs the subset
its runners can host.

## T — Trust and security

### T0 — Secure Boot

**State:** No signing tooling, key management, or loader-side verification.

- [ ] Key generation, storage, and signing tooling for the loader and kernel.
- [ ] Sign `BOOTX64.EFI`; embed the public key and verify the kernel image in the
  loader before handoff.
- [ ] Setup-mode enrollment and a per-machine recovery document.
- [ ] Negative test: an unsigned or modified kernel is rejected.

**Acceptance:** Planned G8 passes: the signed image boots with Secure Boot enforcing,
the unsigned kernel is rejected, and the BIOS path is unaffected.

### T1 — TPM 2.0

**State:** No TPM support; the TPM2 ACPI table is not parsed.

- [ ] Parse the TPM2 table; implement TIS and CRB transports.
- [ ] Command submission, PCR extend/read, and RNG.
- [ ] No-TPM path: continue booting with a warning.

**Acceptance:** PCR read/extend verified with `swtpm` and on hardware; a missing TPM
is non-fatal.

### T2 — Measured boot

**State:** Not started. Boot-contract v3 reserves validated `tcg2_event_log`,
`tcg2_event_log_size`, and `tcg2_event_log_format` fields but no loader fills them.

- [ ] Loader measures the kernel handoff; the kernel extends PCRs.
- [ ] Populate the TCG2 event-log record from firmware and the loader.
- [ ] Event-log dump via shell and serial.

**Acceptance:** Planned G9 passes; PCR values reproduce per machine; the event log
lists firmware → loader → kernel in order.

## R — Research (non-binding)

These tracks never gate a release and are not part of the boot image unless a later
decision promotes them.

### R0 — Rust kernel skeleton

**State:** `kernel/src/lib.rs`, `kernel/Cargo.toml`, and `x86_64-novatos.json` exist;
`make cargo-check` is non-blocking and the Rust tree is not linked into boot.

- [ ] Keep `cargo check` compiling against the pinned toolchain.
- [ ] Re-evaluate annually whether any module should be promoted.

### R1 — musl and ldso experiments

**State:** `user_prog/musl` and `user_prog/ldso` build separately; not packaged or
verified.

- [ ] Keep the experiments buildable.
- [ ] Promote to U1 only through the U1 acceptance criteria.

### R2 — Capability IPC

**State:** `kernel/ipc/` sources are partially compiled; not exposed through syscalls.

- [ ] Document the design intent.
- [ ] Promote only through a new scope decision.

## Known gaps and quick wins

Small, well-scoped items that improve correctness or remove documentation drift:

- Deadline-based `task_sleep_ms()` (K1).
- Map the P1 framebuffer record in the VMM and initialize the framebuffer console
  (P2).
- Replace the in-memory Btrfs WAL with a persisted journal before any write claim
  (S1).
- Keep `docs/archived/` clearly marked as historical; do not cite archived plans as
  current requirements.

## Mapping from the previous milestone numbering

| Previous | Now |
| -------- | --- |
| Milestone 0 — baseline | P0 |
| Milestone 1 — boot contract | P1 |
| Milestone 2 — UEFI path | P2 |
| Milestone 3 — discovery/console | P3 |
| Milestone 4 — interrupts | P4 |
| Milestone 5 — memory | K0 |
| Milestone 6 — hardware | K2a/K2b + H0/H1/H2 |
| Milestone 7 — core services | K1 |
| Milestone 8 — user programs | U0 |
| Milestone 9 — storage | S0–S4 |
| Milestone 10 — compatibility | H1/H2 |
| — | T0–T2 (new) |
| — | R0–R2 (new, non-binding) |

## Decision log

| Date | Decision |
| ---- | -------- |
| 2026-11-17 | C monolithic kernel is the shipping implementation; Rust remains a non-binding research track. |
| 2026-11-17 | BIOS and UEFI are both release-tested loader profiles. |
| 2026-11-17 | Writable Btrfs is committed (single device, metadata and data); snapshots, compression, RAID, encryption, and send/receive are deferred advanced features. |
| 2026-11-17 | Static userland is the release model; dynamic linking is deferred but committed (U1). |
| 2026-11-17 | Physical goal is a 2-3 machine support matrix, added one machine at a time. |
| 2026-11-17 | Committed USB classes: xHCI, hubs, HID keyboard (boot and report), mass storage (BOT/SCSI); audio/video/network classes are non-goals. |
| 2026-11-17 | Secure Boot uses project-owned keys, setup-mode enrollment, documented recovery, no shim; the loader verifies the kernel image. |
| 2026-11-17 | Measured boot is local (PCR extend/read and event log); remote attestation and TPM 1.2 are out of scope. |
| 2026-11-18 | The BIOS loader loads the GDT after the last firmware call and makes the protected-mode far jump the first post-`cr0` instruction; firmware `INT 10h` in a VBE graphics mode leaves its own GDT in GDTR, which faults the jump. |
| 2026-11-18 | ACPI discovery validates RSDP/RSDT/XSDT checksums and lengths, rejects malformed MADT entries without looping, stores interrupt-source overrides, and parses TPM2/HPET for reporting only; interrupt delivery remains on the PIC until P4. |
| 2026-11-18 | The framebuffer console packs pixels as BGR (5-6-5/5-5-5 for 16/15 bpp) because the handoff record carries no pixel-order field; a pixel-order field is deferred until a reference machine needs it. |
| 2026-11-19 | P4 centralizes interrupt completion in a C dispatcher (`exception_dispatch`/`irq_dispatch`): the dispatcher preserves the full register frame, sends slave-then-master PIC EOI (or LAPIC EOI), and owns per-IRQ and spurious counters. Spurious detection is limited to IRQ7/IRQ15 through the PIC in-service register so software `int $0x20` yields remain valid. |
| 2026-11-19 | P4 marks vectors 3/4/5 as DPL3 gates, gives #DF an IST1 stack and NMI an IST2 stack, and treats vectors 8, 10–14, 17, 21, 29, and 30 as error-code exceptions. Vector 17 (#AC) previously consumed a fake error code and misaligned every later frame. |
| 2026-11-19 | P4 selects the LAPIC timer only on the q35 profile (host bridge 8086:29c0) after a CPUID APIC check and PIT-based calibration; `pc` keeps the PIT. `sys_yield()` still reschedules through `int $0x20` but no longer advances the wall-clock tick counter. |
| 2026-11-23 | K2a maps the AHCI ABAR uncached at its direct-map alias in the kernel half instead of identity-mapping it, so user address spaces never inherit a supervisor MMIO mapping. Bus-master IDE PRD entries stay 32-bit, so buffers whose physical range exceeds 4 GiB are rejected rather than truncated. The storage self-test writes only fixture LBAs 1024–1039 and the host verifies the read-only sectors are unchanged. |
| 2026-11-25 | K2b phase 1 keeps xHCI polled: the controller's interrupt enable and the interrupter's IE bit stay clear because the kernel has no IOAPIC/MSI path yet, and command/transfer waiters drain the event ring directly. MMIO is mapped uncached at the direct-map alias, DMA frames come from `paging_alloc_frame()`, and port registers are addressed from the operational base (`CAPLENGTH + 0x400`), not from BAR0. |
| 2026-11-26 | K2b phase 2 reuses the PS/2 ring instead of adding a second input path: the xHCI driver switches a boot keyboard to boot protocol, configures its interrupt-IN endpoint, arms one transfer at a time, and `usbhid.c` injects translated usages through `keyboard_inject_char()`. The shell polls the controller through a keyboard poll hook, so no new task or IRQ path is needed. `make usb-test` uses `-nodefaults` so the USB keyboard is the only input source; PS/2 coverage stays in `make interrupt-test`. |
| 2026-11-26 | Fixed initial kernel-task stack alignment: the heap guarantees only 8-byte alignment, so a kernel task could start with `rsp % 16 == 0` instead of the SysV entry value `8`; aligned SSE spills in variadic helpers such as `serial_printf()` then raised #GP. Task creation now aligns the stack top to 16 bytes and leaves the normal 8-byte entry gap. |

## Revision history

| Date | Changes |
| ---- | ------- |
| 2026-11-26 | Completed K2b phase 2: the xHCI driver switches a boot-protocol keyboard to boot mode, configures its interrupt-IN endpoint, and arms polled reports; `usbhid.c` translates the 8-byte boot report and injects characters into the shared keyboard ring. `make usb-test` starts with `-nodefaults`, injects `help` through the monitor, and requires `[usbhid]` markers and the shell's `Commands:` output. Also fixed initial kernel-task stack alignment after an aligned SSE spill in `serial_printf()` faulted. Report-protocol HID, BOT/SCSI, hubs, and hotplug remain. |
| 2026-11-25 | Completed K2b phase 1: the xHCI driver resets and starts the controller, runs the command/event rings and command-completion waiters, resets root ports, and enumerates devices through device/configuration descriptors and `SET_CONFIGURATION`. `make usb-test` now requires both the `q35` USB keyboard and mass-storage device to enumerate, and CI keeps the gate. HID input, BOT/SCSI, hubs, and hotplug remain. |
| 2026-11-25 | Started K2b phase 0: the kernel scans PCI for an xHCI controller, `make usb-test` boots `q35` with `qemu-xhci`/`usb-kbd`/`usb-storage` and asserts the probe, the shell, and an untouched fixture, and CI runs that baseline. Removed the unused Rust xHCI stub; enumeration and class drivers remain. |
| 2026-11-23 | Completed K2a: ATA PIO and bus-master DMA on `pc` plus a new AHCI driver on `q35`, a range-checked block-device layer, and a 64-entry write-back block cache; `make storage-test` verifies fixture reads/writes, transfers above the 256-sector command limit, and cache hit/invalidate/writeback/eviction behavior, while `make storage-absent-test` keeps the storage-absent boot path. Hardened PRD/PRDT limits, CAP.NP port decoding, DMA completion checks, AHCI link polling, and dirty-eviction error handling. |
| 2026-11-19 | Completed P4: IDT gates use explicit types and IST stacks, exception diagnostics report vector/error code/CR2 and resume trap-class faults, spurious IRQ7/IRQ15 are counted and logged, the keyboard path is verified end-to-end with injected scancodes, and the LAPIC timer runs on `q35` with the PIT retained on `pc`; `make interrupt-test` holds a 60 s stress window on both profiles. |
| 2026-11-18 | Completed P3: ACPI tables are checksum- and bounds-validated with diagnostics, MADT overrides and TPM2/HPET are parsed, and LAPIC/I/O APIC plus timer capability are reported while IRQ delivery stays on the PIC; `make acpi-test` covers malformed fixtures and `make platform-test` verifies ACPI/PCI discovery on `pc` and `q35`. |
| 2026-11-18 | Completed P2: the kernel maps the handed-off framebuffer uncached and runs the console on it for both firmware paths; the BIOS loader selects a VBE linear mode; `UEFI_TEST_MAP_FAULT=3` mutates the firmware map and must recover through the `ExitBootServices` retry; `[fb] console ready` is a required smoke-test marker. |
| 2026-11-18 | Completed P1: contract version 3 carries the framebuffer, kernel-signature, and TCG2 event-log records; the UEFI loader fills the framebuffer from GOP; the kernel enforces a 24 MiB usable-memory minimum; BIOS fault injection plus `make uefi-map-test` cover malformed maps, reserved overlap, oversized images, and low memory. |
| 2026-11-17 | Completed P0: CI covers G0–G4, each test writes `build/log/versions.txt`, the Docker image is digest-pinned, and `toolchain.lock` guards drift. Fixed the UEFI build include path and objcopy conversion, reduced the 16 MiB kdump BSS buffer, and added a build-time check that the kernel stays below the loader image base. |
| 2026-11-17 | Restructured into tracks P/K/S/U/H/T/R. Recorded committed scope (writable Btrfs, USB classes, Secure Boot, measured boot, 2-3 machine matrix), critical path, release gates, decision log, and hardware-matrix handoff. |
| 2026-11-16 | Recorded firmware-backed allocator reservations, stack-bounded demand paging, address-space teardown, and Docker BIOS/user-mode test results for Milestone 5. |
| 2026-11-15 | Reconciled the starting point and milestone progress with current BIOS/UEFI QEMU tests, timer/scheduler behavior, user-mode integration coverage, the syscall argument-forwarding gap, and the unmounted Btrfs state. |
