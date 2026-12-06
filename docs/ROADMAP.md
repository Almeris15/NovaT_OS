# NovaT_OS Roadmap: Virtual Machines to Bare Metal

**Last updated:** 2026-12-06

This roadmap is organized as tracks rather than a single milestone sequence. The
project now carries several committed workstreams at once (boot/platform, storage,
userland, hardware, and trust), and a linear list hides their dependencies.

Status meanings follow [STATUS_MATRIX.md](STATUS_MATRIX.md): **Implemented** means
code exists; **Initialized** means normal boot calls it; **Tested** means a named
test exercises it. “Partial” means a specific path is covered, not the subsystem.

## Table of contents

- [NovaT\_OS Roadmap: Virtual Machines to Bare Metal](#novat_os-roadmap-virtual-machines-to-bare-metal)
  - [Table of contents](#table-of-contents)
  - [Scope and non-goals](#scope-and-non-goals)
    - [Quick status indicators](#quick-status-indicators)
    - [Committed scope](#committed-scope)
    - [Non-goals for this roadmap](#non-goals-for-this-roadmap)
    - [Deferred, but committed later](#deferred-but-committed-later)
  - [Support policy](#support-policy)
  - [Critical path](#critical-path)
  - [Release gates](#release-gates)
  - [CI Test Coverage Mapping](#ci-test-coverage-mapping)
  - [P — Platform and boot](#p--platform-and-boot)
    - [P0 — Baseline and reproducible profiles](#p0--baseline-and-reproducible-profiles)
    - [P1 — Boot contract and memory map](#p1--boot-contract-and-memory-map)
    - [P2 — Dual firmware and framebuffer handoff](#p2--dual-firmware-and-framebuffer-handoff)
    - [P3 — Platform discovery and console](#p3--platform-discovery-and-console)
    - [P4 — Interrupts, exceptions, and timers](#p4--interrupts-exceptions-and-timers)
    - [Security Testing Matrix](#security-testing-matrix)
  - [K — Kernel core](#k--kernel-core)
    - [K0 — Memory management hardening](#k0--memory-management-hardening)
    - [K1 — Scheduler and core services](#k1--scheduler-and-core-services)
    - [K2a — ATA and AHCI](#k2a--ata-and-ahci)
    - [K2b — USB](#k2b--usb)
  - [S — Storage](#s--storage)
    - [S0 — Btrfs read path](#s0--btrfs-read-path)
    - [S1 — On-disk transactions](#s1--on-disk-transactions)
    - [S2 — Tree mutation](#s2--tree-mutation)
    - [S3 — Data path](#s3--data-path)
    - [S4 — Durability](#s4--durability)
    - [Crash Recovery Plan](#crash-recovery-plan)
      - [Current State (S0–S4)](#current-state-s0s4)
      - [Durability Follow-up (Hardware)](#durability-follow-up-hardware)
      - [G6 Storage Crash Test Requirements](#g6-storage-crash-test-requirements)
      - [Recovery Procedure](#recovery-procedure)
  - [U — Userland](#u--userland)
    - [U0 — Static user model](#u0--static-user-model)
    - [U1 — Dynamic linking (deferred start)](#u1--dynamic-linking-deferred-start)
  - [H — Hardware compatibility](#h--hardware-compatibility)
    - [H0 — First reference machine](#h0--first-reference-machine)
    - [H1 — Support matrix (2-3 machines)](#h1--support-matrix-2-3-machines)
    - [H2 — VM matrix](#h2--vm-matrix)
  - [T — Trust and security](#t--trust-and-security)
    - [T0 — Secure Boot](#t0--secure-boot)
    - [T1 — TPM 2.0](#t1--tpm-20)
    - [T2 — Measured boot](#t2--measured-boot)
    - [Deferred Features Tracking](#deferred-features-tracking)
  - [R — Research (non-binding)](#r--research-non-binding)
    - [R0 — Rust kernel skeleton](#r0--rust-kernel-skeleton)
    - [R1 — musl and ldso experiments](#r1--musl-and-ldso-experiments)
    - [R2 — Capability IPC](#r2--capability-ipc)
  - [Change Advisory and Rollback Process](#change-advisory-and-rollback-process)
    - [When Changes Require Documentation](#when-changes-require-documentation)
    - [Rollback Strategies](#rollback-strategies)
    - [Change Notification Protocol](#change-notification-protocol)
  - [Known gaps and quick wins](#known-gaps-and-quick-wins)
  - [Mapping from the previous milestone numbering](#mapping-from-the-previous-milestone-numbering)
  - [Decision log](#decision-log)
  - [Revision history](#revision-history)

## Scope and non-goals

### Quick status indicators

- **Booted in QEMU:** BIOS `pc` (SeaBIOS), UEFI `q35` (OVMF) - TCG only
- **Storage:** ATA/AHCI block transport verified; real-format Btrfs read path verified read-only via `make btrfs-test`; S1 block-level journal crash/replay verified via `make btrfs-trans-test`; S2 metadata mutation (create/rename/unlink, split/merge) verified on a disposable writable image via `make btrfs-mutate-test`; S3 file data writes, fsync ordering, append, truncate, and reboot persistence verified on a disposable writable image via `make btrfs-data-test`; S4/G6 durability matrix (create/update/reboot, interruptions before and after the commit point, torn-header fallback, and corrupt superblock/data/tree rejection) verified via `make storage-crash-test`; not mounted as root; physical power loss unverified
- **User mode:** Static binaries, ring 3 integration via `make test`
- **USB:** xHCI keyboard input and BOT/SCSI in QEMU; hotplug tested
- **Security:** Secure Boot signing and loader verification implemented and gated (T0); TPM 2.0 TIS/CRB commands are gated with `make tpm-test` (T1),
  UEFI measured boot is gated with `make measured-boot-test` (T2); physical TPM and
  firmware validation remains unverified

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
- `T1`/`T2` after T0; QEMU/swtpm validation is independent of H0, while physical
  TPM and firmware validation remains part of H0/H1.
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
| G5 Storage read | `make storage-test`, `make storage-absent-test` | Active | Raw fixture read/write through ATA PIO, bus-master DMA and AHCI, multi-chunk transfers, and block-cache assertions on `pc` and `q35`; boot with storage absent |
| G5b Btrfs read path | `make btrfs-test` | Active | Real-format Btrfs fixture mount, chunk mapping, root/FS/csum trees, metadata and data checksum verification, `ls`/`cat`/`stat` over the VFS, and corrupt/unsupported rejection without panic |
| G5c Btrfs transactions | `make btrfs-trans-test` | Active | Journal commit point, crash before apply, replay before tree validation, commit, abort, and torn-header recovery on a disposable AHCI fixture |
| G5d Btrfs data path | `make btrfs-data-test` | Active | Write/fsync ordering, crash replay, append, truncate, remount/cold-boot persistence, and host-side data/checksum verification on a disposable writable fixture |
| G6 Storage durability | `make storage-crash-test` | Active | Create/update/reboot persistence, interruptions before and after the journal commit point, torn-header fallback, and superblock/data/tree corruption rejection |
| G7 Hardware | Manual, logged | Planned | Per-machine boot record in `reference/HARDWARE_MATRIX.md` |
| G8 Secure Boot | `make secureboot-test` | Active | Signed image boots; unsigned, truncated, modified, and foreign-key kernels rejected; loader and firmware enforcement exercised in OVMF |
| G8b TPM driver | `make tpm-test` | Active | Non-fatal no-TPM boot; TIS and CRB PCR read/extend and GetRandom against `swtpm` |
| G9 Measured boot | `make measured-boot-test` | Active | UEFI/OVMF firmware log plus loader PCR 4 and kernel PCR 8 events; shell dump; PCR 8 reproduces across fresh swtpm state |
| G10 USB | `make usb-test` | Active | xHCI keyboard and mass storage in QEMU and on hardware. QEMU baseline covers controller bring-up, root-port and hub enumeration/configuration, report-protocol HID keyboard input reaching the shell, BOT/SCSI read/write/verify, storage and keyboard hotplug, and an untouched fixture. Physical controllers and non-`q35` host controllers remain. |

CI runs G0-G4, G1b/G1c, G5/G5b/G5c/G5d/G6, G8 Secure Boot, G8b TPM, G9 measured boot, and the K2b phase-2 USB
input/enumeration baseline on every push: build and toolchain-lock check, then one job each for
`make test`, `make u0-test`, `make uefi-smoke-test`, `make uefi-map-test`, `make bootloader-test`,
`make acpi-test`, `make platform-test`, `make interrupt-test`, `make memory-test`,
`make storage-test`, `make btrfs-test`, `make btrfs-trans-test`,
`make btrfs-mutate-test`, `make btrfs-data-test`, `make storage-crash-test`,
`make tpm-test`, `make measured-boot-test`, `make usb-test`, and `make secureboot-test`.
The remaining gates are added when their targets exist.

## CI Test Coverage Mapping

| CI Job | Primary Gates | Secondary Checks | Fails When |
| -------- | -------------- | ------------------ | ------------ |
| build-and-check | G0 | Toolchain-lock validation | Build errors, version drift |
| test-qemu-bios | G1, G1c, G4 | Platform discovery, interrupts | BIOS shell timeout, interrupt storm |
| user-launch-u0 | U0 | `PATH` resolution, rejected-ELF survival | Packaged launch fails or the shell dies after a bad image |
| test-q35-uefi | G2, G1b, G1c, G4 | UEFI framebuffer, ACPI/PCI | OVMF boot failure, PCI enumeration incomplete |
| uefi-map-faults | G3 (map mutation) | ExitBootServices retry | Malformed map recovery fails |
| bootloader-stress | G3 (all fault cases) | Short reads, signature validation | Image too large, missing sectors |
| storage-io-test | G5 (read/write) | Cache semantics, multi-chunk transfers | Block I/O errors on fixture |
| btrfs-read-test | G5b | Chunk map, tree roots, metadata/data checksums, VFS `ls`/`cat`/`stat` | Mount, read, checksum, or rejection path fails |
| btrfs-trans-test | G5c | Journal commit point, crash replay, abort, torn header | Pre-commit state lost, replay diverges, or rollback fails |
| btrfs-data-test | G5d | File data/checksum writes, commit ordering, replay, append, truncate, reboot persistence | Old state is lost before commit, replay/content/checksum verification fails |
| storage-crash-test | G6 | Create/update/reboot cycle, pre/post-commit interruption, torn-header fallback, corrupt superblock/data/tree rejection | Persistence, recovery, or safe rejection diverges from the documented behavior |
| tpm-test | G8b | No-device boot, TIS and CRB PCR read/extend and GetRandom | Missing device prevents boot, command transport fails, PCR does not change, or RNG request fails |
| measured-boot-test | G9 | OVMF firmware log, loader PCR 4, kernel PCR 8, sysfs shell dump, fresh-state PCR reproducibility | Event ordering, PCR extension/readback, shell dump, or reproducibility fails |
| memory-fault-inject | - | Guard page, OOM handling, NX violations | Fault injection suite fails |
| secureboot-signature | G8 | Loader verification, OVMF key enrollment | Signed image rejected or invalid signature accepted |

**Note:** `make uefi-map-test` and `make bootloader-test` inject fault conditions;
they validate the system rejects or recovers correctly.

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

### Security Testing Matrix

| Test | Command | Status | Coverage |
| ------ | --------- | -------- | ---------- |
| T-MEMORY-FAULT | `make memory-test` | Active | Guard page, NX violation, OOM handling, invalid frame free |
| T-INVALID-ELF | `make u0-test` (partial) | Active (partial) | Zero-length/truncated image rejection with the shell surviving; corrupt headers, bad sections, and relocation overflow remain deferred |
| T-DOWNRIGHT-ATTEMPT | `user_prog/downright.c` | Planned | Kernel pointers, read user memory as kernel |
| T-SIGBUS-FLOOD | Shell test harness | Planned | Repeated SIGBUS triggers stability, no cascading faults |

**Security principles:** Fail-safe defaults, principle of least privilege, explicit resource tracking, and graceful degradation. All gates run in CI under TCG before physical validation.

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

**State:** Implemented for the real on-disk format and covered by `make btrfs-test`;
the filesystem is mounted read-only at `/disk`, while writes remain deferred to
later storage tracks.

Supported subset: one device, single-copy chunks, 4096-byte sectors/nodes,
BLAKE2b-256 checksums, no compression, `MIXED_BACKREF`/`MIXED_GROUPS`/
`EXTENDED_IREF`/`SKINNY_METADATA`/`NO_HOLES`. Multi-device, RAID/DUP,
`BLOCK_GROUP_TREE`, compression, and encryption are rejected at mount.

- [x] Fixture image generator with known files and metadata, plus superblock,
  feature, metadata, and data fault variants.
- [x] Mount read-only at `/disk`: superblock at `0x10000`, BLAKE2b checksum,
  system chunk array, root/FS/checksum tree roots, feature validation.
- [x] Metadata and data checksums (BLAKE2b in `kernel/lib/crypto.c`), verified per
  4 KiB sector against `EXTENT_CSUM`.
- [x] Inline, regular, preallocated, and sparse-hole extents; nested paths,
  `seek`, and large files.
- [x] Shell assertions through the VFS: `mount`, `ls`, `cat`, `stat`.
- [x] Corrupt or unsupported images fail safely with diagnostics instead of
  panicking, and the fixtures stay byte-identical.

**Acceptance:** A real-format Btrfs fixture mounts read-only, `ls`/`cat`/`stat`
succeed, metadata and data checksums are enforced, and a corrupt fixture is
rejected without panic. The raw transport path beneath it is already covered by
G5 (`make storage-test`).

### S1 — On-disk transactions

**State:** Implemented and covered by `make btrfs-trans-test`. `btrfs_trans.c` is a
block-level redo journal in the 1 MiB area Btrfs reserves below the first chunk
(`0x20000..0x100000`). A transaction writes entry payloads and checksums, then a
COMMITTED header; that synced header is the commit point. Replay before mount
applies committed entries idempotently, so a crash during apply converges on the
next boot. Two alternating header slots make a torn newest header recoverable
from the previous commit, per-entry checksums cover the target, length, and
payload so a corrupted entry is rejected instead of applied, and a header that
was never committed is discarded. The journal is optional: an image
with an empty journal area (including standard `mkfs.btrfs` output) mounts
normally. The journal is not a Btrfs log tree, so a filesystem modified through
this path is not expected to be mounted by another Btrfs implementation yet.

- [x] Persist transactions to a dedicated journal, sync at the commit point, and
  replay them before any tree block is read.
- [x] Crash-injection harness: `make btrfs-trans-test` kills QEMU after the
  COMMITTED header but before apply, and verifies the pre-commit state and the
  converged replay on the next boot; a torn newest header must fall back to the
  previous commit.
- [x] Abort and rollback: uncommitted entries are discarded; a committed
  transaction is never silently dropped.

**Acceptance:** An injected crash yields the pre-commit state; replay converges
without corruption. Covered by `make btrfs-trans-test` (commit before apply,
replay, commit, abort, and torn-header recovery).

### S2 — Tree mutation

**State:** Implemented for metadata and covered by `make btrfs-mutate-test`.
`btrfs_mutate.c` rebuilds the affected tree from a key-ordered in-memory item
list: it applies insert/replace/delete to the collected items, repacks leaves and
internal nodes bottom-up (greedy packing gives splits and merges), CoW-allocates
every new block, journals all writes, and only then swaps the FS root and root
tree root and rewrites the superblock. The transaction either commits fully or
rolls back the allocator, so a failed mutation leaves the previous generation
intact. `btrfs_alloc.c` is a NovaT append allocator whose state block
(`NVTALLOC`) lives in a reserved block of the mixed chunk and records the
allocation cursor, a persisted free list, `next_inode`, and `next_dir_index`;
frees are deferred until the transaction commits so old blocks are never reused
before the journal makes the new tree durable. `mount <dev> /disk rw` validates
that state block; a standard `mkfs.btrfs` image without it stays read-only.
Metadata only: `create`/`mkdir`/`rename`/`unlink` write `INODE_ITEM`,
`DIR_ITEM`, `DIR_INDEX`, and `INODE_REF` items; S3 (next section) adds file data
writes and checksum-tree pruning.
The extent tree and checksum tree are not updated; the allocator state is the
persisted allocation record, and unlink frees the inode's data extents.

- [x] Item insert/delete and node split/merge through the rebuild path.
- [x] Inode and directory item updates, including the CRC32C `DIR_ITEM` hash,
  `DIR_INDEX`, and classic `INODE_REF` entries.
- [x] Persist extent allocation and free; update generation and root pointers in
  the FS root item, root tree, and superblock, committed through the S1 journal.
- [x] Shell writes on a writable mount: `touch`, `mkdir`, `mv`, `rm`.
- [x] `make btrfs-mutate-test`: three boots over one disposable fixture
  (create/rename/unlink/split, cold-boot merge, final cold boot), an independent
  host-side tree walk that re-checks the on-disk `DIR_ITEM` entries, and an
  allocator/superblock generation check.

**Acceptance:** create/rename/unlink survive remount in a disposable image.
Covered by `make btrfs-mutate-test`.

### S3 — Data path

**State:** Implemented for bounded file data and covered by
`make btrfs-data-test`. A write is a bounded read-modify-write: the current
contents are read back through the verified read path, merged with the new bytes,
and rewritten as freshly allocated 4 KiB data blocks. Each block is journaled,
hashed with BLAKE2b-256, and paired with an `EXTENT_CSUM` item; the inode's
`EXTENT_DATA` items and `INODE_ITEM` are rebuilt in the same transaction.
Replacing the data frees the old blocks and prunes their checksum items through
the mutation engine, so the checksum tree now follows writes and truncation.
The journal commit point orders the data blocks, checksum tree, filesystem tree,
root tree, superblock, and allocator state: a crash before it leaves the previous
file intact, and a crash after it is replayed before the next mount.
`fsync`/`sync` is a durability barrier because every write commits synchronously.

- [x] Data-block allocation, BLAKE2b checksums, and `EXTENT_CSUM` items on write.
- [x] `fsync`/`sync` flush ordering; superblock commit and root swap.
- [x] create, append, and truncate (bounded to 128 KiB per file, 32 data blocks).
- [x] Shell `truncate` and `sync` on a writable `/disk`; `echo` writes to `/disk`.
- [x] `make btrfs-data-test`: three boots over one disposable fixture
  (write/fsync/crash-point, replay/append/truncate/remount, final cold boot), an
  independent host-side data and checksum walk, and an allocator/generation check.

**Acceptance:** Written files survive reboot; the fsync ordering test passes.
Covered by `make btrfs-data-test`.

**Limits:** Writes rewrite the whole file from a 128 KiB static buffer, so larger
files are rejected; the extent tree is not updated and the `NVTALLOC` allocator
state remains the allocation record; the journal is not a Btrfs log tree.

### S4 — Durability

**State:** Implemented and covered by `make storage-crash-test` (G6). The gate
drives seven scenarios over disposable `NVTALLOC` fixtures, selecting the
scenario and boot phase through a control block in the fixture's reserved
pre-journal area (0x1F000). The host kills QEMU at each injected interruption and
independently verifies the on-disk trees, journal state, data checksums, and
superblock generation between boots.

- [x] create/read/update/reboot cycle: three cold boots create pattern A, read it
  back and update to pattern B, then read B after another reboot.
- [x] Power-loss-like interruption matrix: interrupt before the journal COMMITTED
  header (the previous committed data survives), interrupt after it (the next
  mount replays the update), and tear the newest header (mount falls back to the
  previous applied commit).
- [x] Corruption detection and a documented recovery strategy: a corrupt
  superblock or metadata tree block is rejected at mount with diagnostics, and a
  corrupt data block fails its BLAKE2b checksum on read while unrelated files
  remain readable. Recovery is automatic journal replay or header fallback;
  otherwise the image is left untouched and read-only.
- [x] Physical-media writes stay disabled: a read-write mount requires the NovaT
  `NVTALLOC` allocator state block, which only the disposable fixtures carry, so a
  standard `mkfs.btrfs` image (and therefore physical media) mounts read-only.

**Acceptance:** `make storage-crash-test` passes; every injected failure has a
defined recovery. Physical-media power loss remains H0/H1 work and is not claimed
by this gate.

**Limits:** The matrix runs under QEMU/TCG with host-side process kills rather
than a physical power cut; the control block is a test device outside the on-disk
format; and the journal is not a Btrfs log tree.

### Crash Recovery Plan

#### Current State (S0–S4)

- **Persistent redo journal:** `btrfs_trans.c` writes block images and checksums to the reserved first-megabyte area, then commits with a synced header; replay runs before tree validation
- **Crash simulation:** `make btrfs-trans-test` stops at the commit point, kills QEMU, and re-boots; a torn newest header must recover from the previous commit
- **Tree mutation:** `btrfs_mutate.c` rebuilds the affected tree from a key-ordered item list, CoW-allocates new blocks, and commits the new roots through the journal; `make btrfs-mutate-test` proves create/rename/unlink survive remount
- **Data path:** `btrfs_data.c` rewrites a file's 4 KiB data blocks with BLAKE2b checksums and `EXTENT_CSUM` items, frees and prunes the replaced blocks, and commits the filesystem, checksum, and root trees through the journal; `make btrfs-data-test` proves write/fsync ordering, crash replay, append, truncate, and reboot persistence
- **Durability matrix:** `make storage-crash-test` interrupts a real data transaction before and after the COMMITTED header, tears the newest header, and corrupts the superblock, metadata, and data blocks; the host verifies the surviving on-disk state and the kernel verifies recovery or safe rejection on reboot
- **Recovery strategy:** A failed mutation rolls back the allocator and leaves the previous generation mounted; Btrfs superblock validated on each boot
- **Metadata consistency:** Checksums verify data integrity but cannot repair corrupted trees

#### Durability Follow-up (Hardware)

1. [x] Implement journal persistence with a dedicated journal and replay on mount (S1).
2. [x] Add crash-injection harness: stop at the commit point, kill QEMU, replay, and test torn-header recovery.
3. [x] Define abort/rollback path for partial transactions.
4. [ ] Validate recovery on hardware after injected power loss. This is H0/H1
   work; the S4 software gate runs under QEMU/TCG and does not claim physical
   power-loss behavior.

#### G6 Storage Crash Test Requirements

- [x] Write to fixture, reboot, verify data survives (`make storage-crash-test` scenario 1).
- [x] Inject commit interruption (kill QEMU during write; before and after the
  commit point, plus torn-header fallback; scenarios 2-4).
- [x] Corrupt image and verify safe rejection with diagnostic output (superblock,
  metadata tree, and data checksum; scenarios 5-7).
- [x] Document recovery procedure in release notes (see below and
  [`reference/BTRFS_ONDISK_FORMAT.md`](reference/BTRFS_ONDISK_FORMAT.md) §12).

#### Recovery Procedure

1. Boot from the read-only loader media. Normal boot never mounts a data device
   as root; `mount <dev> /disk rw` is the only write path.
2. A committed journal is replayed before any tree block is read. If the newest
   header is torn, mount falls back to the previous applied commit and logs
   `newest header is torn, using the previous commit`.
3. If the superblock, chunk tree, filesystem tree, or checksum tree fails
   validation, mount returns an error and leaves the device untouched; the shell
   continues to run. Read the `[btrfs]` diagnostic and stop.
4. If a data checksum fails, the read returns an error and no bytes from that
   sector are returned; unrelated files remain accessible.
5. Blocks freed by a transaction are not reused until the commit point is
   durable, so an interrupted transaction leaves the previous generation intact.
6. There is no fsck or repair path. Copy the diagnostic output and the image for
   offline analysis; do not mount a rejected image read-write.

## U — Userland

### U0 — Static user model

**State:** Ring-3 integration and static packaged-user launch are implemented. A clean BIOS/UEFI image embeds a curated static user-program archive under `/bin` (the BIOS stage cannot stage a full archive above the 0xA0000 hole; see `bootloader/boot.asm`); shell `exec` resolves bare names through `PATH` and forwards argv plus the shell environment.

**Implemented:**

- [x] Invalid ELF images are rejected by the loader without killing the caller; `make u0-test`/`make test` exec a zero-length file and require the shell to survive
- [x] Anonymous mmap zero-fill and release exercised through tests
- [x] Syscall ABI formally documented (error conventions, register preservation rules) in [`docs/reference/SYSCALL_ABI.md`](reference/SYSCALL_ABI.md)
- [x] Install static `user_prog/` binaries into the test image for deterministic launch tests
- [x] Shell `exec` with argv/env support (`env`, `setenv`, `unsetenv`) and `PATH` resolution for bare names

**Acceptance:** A clean build produces a test image containing the packaged
binaries. `make test` injects `exec /bin/u0test alpha beta` through the shell and
requires deterministic `[U0] PASS` output, argv forwarding, and environment
delivery. `make u0-test` additionally rejects a zero-length ELF (the shell must
keep running) and launches the same binary by bare name (`exec u0test alpha beta
bare`) to cover `PATH` resolution.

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

**State:** BIOS `pc` (SeaBIOS) and UEFI `q35` (OVMF) profiles are implemented and tested in CI; VirtualBox 7.2.22+ has a BIOS/PIIX3 profile helper but remains manual-evidence pending. KVM and `swtpm` profiles are not integrated.

- [x] `q35` profile: AHCI, xHCI keyboard, boot-tested with OVMF 128 MiB
- [ ] VirtualBox 7.2.22+ BIOS profile: 128 MiB, PIIX3/440FX, IDE disk, BIOS,
  ACPI + I/O APIC + HPET enabled, PIT/PS/2 fallback variants, COM1 raw file
- [ ] KVM profile when available (requires host support and testing)
- [x] `swtpm` profile for T1/T2 (`make tpm-test` and `make measured-boot-test`)
- [x] Additional memory sizes verified: 64, 128, 256 MiB in QEMU smoke tests

**Acceptance:** Every named profile is documented and repeatable; CI runs the subset
its runners can host. q35's firmware settings, device topology, and serial console output are captured for release notes.

## T — Trust and security

### T0 — Secure Boot

**State:** Implemented and tested (G8). QEMU/OVMF loader and firmware-enforcement paths are covered.

- [x] Key generation tooling for project-owned kernel keys and loader PK/KEK/db keys
- [x] Key storage and secure rotation procedures documented
- [x] Sign `BOOTX64.EFI` and kernel image; embed the kernel public key in the loader
- [x] Loader verifies kernel signature before handoff
- [x] Setup-mode enrollment tool for OVMF and documented physical firmware procedure
- [x] Recovery and rotation documentation for compromised keys
- [x] Negative tests for missing, truncated, modified, and foreign-key signatures

**Acceptance:** `make secureboot-test` passes in Docker/OVMF, including signed-loader boot and rejection of unsigned loaders under firmware enforcement, plus fail-closed kernel signature cases. BIOS is unaffected. Physical-machine enrollment remains part of H0/H1.

### T1 — TPM 2.0

**State:** Implemented and initialized for TIS and CRB; `make tpm-test` verifies both interfaces and the non-fatal no-device path under QEMU/swtpm. Physical TPMs remain unverified.

- [x] Wire parsed TPM2 ACPI information to TIS/CRB initialization
- [x] Implement MMIO command submission, PCR extend/read, and GetRandom
- [x] No-TPM path: continue booting with `[tpm] disabled` serial marker
- [x] Boot-contract fields reserved for event log pointers

**Acceptance:** `make tpm-test` verifies PCR read/extend and GetRandom with TIS and
CRB backed by `swtpm`; missing TPM is non-fatal. Physical TPM behavior is pending
H0/H1 and is not claimed by the QEMU gate.

### T2 — Measured boot

**State:** Implemented for UEFI/OVMF with QEMU/swtpm and gated by G9. BIOS and
physical firmware are not verified.

- [x] Loader kernel signature record field exists (P1)
- [x] Loader measures the authenticated kernel image into PCR 4
- [x] Hand off the firmware/loader TCG2 log; kernel extends PCR 8 and appends its event
- [x] Event-log text dump via shell `cat /sys/kernel/measured-boot/log` and serial

**Acceptance:** `make measured-boot-test` verifies firmware → loader → kernel event
ordering, shell access, and reproducible PCR 8 values across fresh swtpm states on
the UEFI/OVMF QEMU profile. Physical firmware and TPM behavior remain unverified.

### Deferred Features Tracking

Features deferred beyond current release scope, each with entry criteria:

| Track | Feature | Entry Criteria | Target | Blocker |
| ------- | --------- | ---------------- | -------- | --------- |
| D-BTRFS-ADV | Btrfs snapshots | S4 durability gate (met 2026-12-06) | Post-S4 | Not started; extent tree and repair path first |
| D-BTRFS-ADV | Compression algorithm | S4 durability gate (met 2026-12-06) | Post-S4 | Extent tree and repair path first |
| D-BTRFS-ADV | RAID5/10 support | Single-device writes verified | Post-S4 | Block layer limits |
| D-BTRFS-ADV | Encryption layer | Secure Boot (T0) pass | Anytime | Security model first |
| D-NET | Network stack basics | P4 interrupts stable, H2 q35 tested | Post-H2 | Interrupt delivery verified |
| D-GFX | VGA framebuffer capture | P2 framebuffer console ready | Current state | Already mapped |
| D-AUD | Basic audio playback | P3/H0 hardware validation | Post-H1 | Sound card not in scope yet |

Deferred items remain outside the release gates unless promoted through explicit decision log entry.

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

## Change Advisory and Rollback Process

### When Changes Require Documentation

1. **Feature gates that modify user-visible behavior:** Storage writes, secure boot enrollment, measured boot PCR logging
2. **Security-critical code paths:** Memory safety checks, privilege escalation guards, interrupt handler modifications
3. **Hardware compatibility additions/removals:** New platform support, driver deprecation notices

### Rollback Strategies

| Scenario | Rollback Action | Verification |
| ---------- | ----------------- | --------------- |
| Storage write fails G6 | Revert to read-only Btrfs; mark disk as degraded | Read verification, checksum validation |
| Secure Boot key compromise | Rotate keys in setup mode; regenerate signatures | Boot unsigned kernel rejected, new signature accepted |
| TPM driver regression | Disable T1, continue boot with warning | Serial shows `[tpm] disabled` marker |
| USB hotplug causes instability | Revert to polled-only mode, disable IRQ paths | `make usb-test` still passes with `-nodefaults` |

### Change Notification Protocol

- Update `docs/ROADMAP.md` revision history with date and impact summary
- Modify release notes in `RELEASE.md` (when created) or commit message
- Tag affected build artifacts with changelog hash if CI integration exists

## Known gaps and quick wins

Small, well-scoped items that improve correctness or remove documentation drift:

**Completed but not removed from backlog:**

- Deadline-based `task_sleep_ms()` (K1) - implemented but needs acceptance test update

**Pending work:**

- Map P1 framebuffer record through VMM direct-map alias, not huge page overlay (P2 edge case)
- Fix H0/H1 hardware matrix: document recovery path and firmware settings per machine (blocked on H0 acceptance)
- Update decision log entries with timestamps and change IDs for audit trail

**Documentation drift:**

- Keep `docs/archived/` clearly marked as historical; do not cite archived plans as current requirements
- CI job descriptions kept in sync with actual gate coverage (see CI Test Coverage Mapping)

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
| 2026-12-06 | Completed S4/G6 with `make storage-crash-test`: the kernel selects one of seven scenarios and a boot phase from a control block in the fixture's reserved pre-journal area (0x1F000), and the host kills QEMU at each interruption point and re-checks the image between boots. Scenarios cover the create/read/update/reboot cycle; interruption before the COMMITTED header (previous data survives, no replay); interruption after it (next mount replays); a torn newest header (fallback to the previous applied commit); and safe rejection of a corrupt superblock, data block, or metadata tree block with diagnostics. The crash hook writes and syncs journal entries before stopping, and corrupt-data detection relies on the existing BLAKE2b `EXTENT_CSUM` check. Physical-media writes remain gated by the `NVTALLOC` state block, so standard and physical images stay read-only; hardware power-loss validation stays under H0/H1. |
| 2026-12-06 | Completed T2/G9 for UEFI/OVMF: loader measures the authenticated kernel into PCR 4, the kernel extends PCR 8 and appends the TCG2 event, and the shell/serial expose a bounded log; fresh-state PCR reproducibility is tested with swtpm. BIOS and physical firmware remain unverified. |
| 2026-12-05 | Completed S3 with a bounded read-modify-write data path: `btrfs_data.c` reads the current file back through the verified read path, merges the new bytes, allocates 4 KiB data blocks, writes each block to the journal, hashes it with BLAKE2b-256, and adds `EXTENT_CSUM` items; `btrfs_mutate.c` now also rebuilds the checksum tree, prunes checksums for freed data ranges, and updates both FS and checksum root items in one transaction. The journal commit point orders data blocks, checksum tree, filesystem tree, root tree, superblock, and allocator state; a crash before it leaves the previous file intact, a crash after it is replayed before the next mount. `fsync`/`sync` is a durability barrier because writes commit synchronously. Added `make btrfs-data-test`: three boots (write/fsync/crash-point, replay/append/truncate/remount, final cold boot), a host-side data/checksum walk, and allocator/generation checks. Writes are bounded to 128 KiB per file (32 data blocks); the extent tree is still not updated. |
| 2026-12-04 | Completed S2 with a rebuild strategy: the mutation path collects a tree's items in key order, applies insert/replace/delete in memory, repacks leaves and internal nodes bottom-up with greedy packing (splits and merges), CoW-allocates and journals every new block, and only then swaps the FS/root-tree roots and superblock. A failed transaction rolls back the allocator so the previous generation stays mounted. Allocation state is a NovaT `NVTALLOC` block in the mixed chunk (cursor, persisted free list, `next_inode`, `next_dir_index`), so only images carrying it mount read-write. S2 is metadata-only: data writes, extent-tree updates, and checksum-tree pruning remain S3. |
| 2026-12-03 | S1 uses a NovaT block-level redo journal in Btrfs's reserved first megabyte, not a Btrfs log tree: a synced COMMITTED header is the commit point and replay is idempotent. File-level durability still requires S2/S3 to journal tree and data updates. |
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
| 2026-12-02 | S0 reads the real Btrfs on-disk format and rejects anything it cannot verify: one device, single-copy chunks, 4096-byte sectors/nodes, BLAKE2b-256, no compression/encryption, and only `MIXED_BACKREF`/`MIXED_GROUPS`/`EXTENDED_IREF`/`SKINNY_METADATA`/`NO_HOLES` incompatible bits. Unsupported or corrupt images fail at mount with diagnostics rather than being partially read, and data sectors are checked against `EXTENT_CSUM` before any byte is returned. |
| 2026-12-02 | Keyboard layout is a runtime selection (`keymap us / fr`) shared by the PS/2 and USB HID paths. HID usage IDs are treated as physical positions and translated through the same tables; the 8-bit console font maps accented keys to their ASCII base letter, and AltGr supplies the French number-row characters. Only US QWERTY and French AZERTY are implemented. |

## Revision history

| Date | Changes |
| ---- | ------- |
| 2026-12-03 | Completed S1: `btrfs_trans.c` is a block-level redo journal in the reserved first megabyte, with a synced COMMITTED header as the commit point, idempotent replay before tree validation, per-entry checksums over target/length/payload, and alternating header slots for torn-write recovery. Added `make btrfs-trans-test` (G5c), which kills QEMU after commit but before apply, verifies the pre-commit state, requires replay on the next boot, and covers commit, abort, and torn-header fallback. The journal is not a Btrfs log tree and file-level writes remain S2/S3 work. |
| 2026-12-02 | Completed S0 against the real on-disk format: superblock at `0x10000`, system chunk array, 101-byte node header, 17-byte keys, extent checksums, and atomic rejection of corrupt/unsupported images; `make btrfs-test` now covers mount, chunk map, tree roots, paths, `ls`/`cat`/`stat`, data checksums, sparse files, and four rejection fixtures, and is a CI gate (G5b). Fixed `console_printf` length modifiers and zero padding, corrected `date` to the 100 Hz tick source, and added runtime US/AZERTY keyboard layouts (`keymap`) for PS/2 and USB HID with gate coverage. |
| 2026-11-28 | Added **Security Testing Matrix** section after P4 with planned test gates, Added **Crash Recovery Plan** after S4 documenting current state and G6 requirements, Added **CI Test Coverage Mapping** table showing which CI jobs cover which gates, Added **Change Advisory and Rollback Process** with rollback strategies for common scenarios, Updated **H2 VM matrix** to correctly reflect q35 profile exists (contradiction fixed), Updated **U0 Static user model** to mark implemented items (Invalid ELF, anonymous mmap), Expanded **T-track (Trust/Security)** with detailed implementation notes and dependencies, Added **Deferred Features Tracking** table for future work outside current scope, Fixed **Known gaps** section to distinguish completed vs pending items, Updated quick status indicators at top for easy reference |
| 2026-11-26 | Completed K2b phase 2: the xHCI driver switches a boot-protocol keyboard to boot mode, configures its interrupt-IN endpoint, and arms polled reports; `usbhid.c` translates the 8-byte boot report and injects characters into the shared keyboard ring. `make usb-test` starts with `-nodefaults`, injects `help` through the monitor, and requires `[usbhid]` markers and the shell's `Commands:` output. Also fixed initial kernel-task stack alignment after an aligned SSE spill in `serial_printf()` faulted. Report-protocol HID, BOT/SCSI, hubs, and hotplug remain. |
| 2026-11-25 | Completed K2b phase 0 & 1: The kernel scans PCI for an xHCI controller, `make usb-test` boots `q35` with `qemu-xhci`/`usb-kbd`/`usb-storage` and asserts the probe, the shell, and an untouched fixture, and CI runs that baseline. Removed the unused Rust xHCI stub; enumeration and class drivers remain.the xHCI driver resets and starts the controller, runs the command/event rings and command-completion waiters, resets root ports, and enumerates devices through device/configuration descriptors and `SET_CONFIGURATION`. `make usb-test` now requires both the `q35` USB keyboard and mass-storage device to enumerate, and CI keeps the gate. HID input, BOT/SCSI, hubs, and hotplug remain. |
| 2026-11-23 | Completed K2a: ATA PIO and bus-master DMA on `pc` plus a new AHCI driver on `q35`, a range-checked block-device layer, and a 64-entry write-back block cache; `make storage-test` verifies fixture reads/writes, transfers above the 256-sector command limit, and cache hit/invalidate/writeback/eviction behavior, while `make storage-absent-test` keeps the storage-absent boot path. Hardened PRD/PRDT limits, CAP.NP port decoding, DMA completion checks, AHCI link polling, and dirty-eviction error handling. |
| 2026-11-19 | Completed P4: IDT gates use explicit types and IST stacks, exception diagnostics report vector/error code/CR2 and resume trap-class faults, spurious IRQ7/IRQ15 are counted and logged, the keyboard path is verified end-to-end with injected scancodes, and the LAPIC timer runs on `q35` with the PIT retained on `pc`; `make interrupt-test` holds a 60 s stress window on both profiles. |
| 2026-11-18 | Completed P1, P2 & P3: contract version 3 carries the framebuffer, kernel-signature, and TCG2 event-log records; the UEFI loader fills the framebuffer from GOP; the kernel enforces a 24 MiB usable-memory minimum; BIOS fault injection plus `make uefi-map-test` cover malformed maps, reserved overlap, oversized images, and low memory. The kernel maps the handed-off framebuffer uncached and runs the console on it for both firmware paths; the BIOS loader selects a VBE linear mode; `UEFI_TEST_MAP_FAULT=3` mutates the firmware map and must recover through the `ExitBootServices` retry; `[fb] console ready` is a required smoke-test marker.ACPI tables are checksum- and bounds-validated with diagnostics, MADT overrides and TPM2/HPET are parsed, and LAPIC/I/O APIC plus timer capability are reported while IRQ delivery stays on the PIC; `make acpi-test` covers malformed fixtures and `make platform-test` verifies ACPI/PCI discovery on `pc` and `q35`. |
| 2026-11-17 | Completed P0: CI covers G0–G4, each test writes `build/log/versions.txt`, the Docker image is digest-pinned, and `toolchain.lock` guards drift. Fixed the UEFI build include path and objcopy conversion, reduced the 16 MiB kdump BSS buffer, and added a build-time check that the kernel stays below the loader image base. Restructured into tracks P/K/S/U/H/T/R. Recorded committed scope (writable Btrfs, USB classes, Secure Boot, measured boot, 2-3 machine matrix), critical path, release gates, decision log, and hardware-matrix handoff. |
| 2026-11-16 | Recorded firmware-backed allocator reservations, stack-bounded demand paging, address-space teardown, and Docker BIOS/user-mode test results for Milestone 5. |
| 2026-11-15 | Reconciled the starting point and milestone progress with current BIOS/UEFI QEMU tests, timer/scheduler behavior, user-mode integration coverage, the syscall argument-forwarding gap, and the unmounted Btrfs state. |
