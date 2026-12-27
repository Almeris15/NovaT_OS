# NovaT_OS Roadmap: Virtual Machines to Bare Metal

**Last updated:** 2026-12-19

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
    - [Personal-use release path (guidance)](#personal-use-release-path-guidance)
    - [Non-goals for this roadmap](#non-goals-for-this-roadmap)
    - [Deferred, but committed later](#deferred-but-committed-later)
  - [Support policy](#support-policy)
  - [Critical path](#critical-path)
  - [Release gates](#release-gates)
  - [CI Test Coverage Mapping](#ci-test-coverage-mapping)
  - [F — Refinement plan](#f--refinement-plan)
    - [F0 — Baseline stabilization](#f0--baseline-stabilization)
    - [F1 — Reliability and correctness](#f1--reliability-and-correctness)
    - [F2 — Usability and userland](#f2--usability-and-userland)
    - [F3 — Storage scale and interoperability](#f3--storage-scale-and-interoperability)
    - [F4 — Security and release hardening](#f4--security-and-release-hardening)
    - [F5 — Continuous quality](#f5--continuous-quality)
    - [Refinement sequencing](#refinement-sequencing)
  - [P — Platform and boot](#p--platform-and-boot)
    - [P0 — Baseline and reproducible profiles](#p0--baseline-and-reproducible-profiles)
    - [P1 — Boot contract and memory map](#p1--boot-contract-and-memory-map)
    - [P2 — Dual firmware and framebuffer handoff](#p2--dual-firmware-and-framebuffer-handoff)
    - [P3 — Platform discovery and console](#p3--platform-discovery-and-console)
    - [P4 — Interrupts, exceptions, and timers](#p4--interrupts-exceptions-and-timers)
    - [P5 — Guest clock and time](#p5--guest-clock-and-time)
    - [P6 — VM image release and installation](#p6--vm-image-release-and-installation)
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
    - [S5 — Persistent VM storage groundwork](#s5--persistent-vm-storage-groundwork)
    - [Crash Recovery Plan](#crash-recovery-plan)
      - [Current State (S0–S4)](#current-state-s0s4)
      - [Durability Follow-up (Hardware)](#durability-follow-up-hardware)
      - [G6 Storage Crash Test Requirements](#g6-storage-crash-test-requirements)
      - [Recovery Procedure](#recovery-procedure)
  - [U — Userland](#u--userland)
    - [U0 — Static user model](#u0--static-user-model)
    - [U1 — Dynamic linking (complete)](#u1--dynamic-linking-complete)
    - [U2 — Usable console userland](#u2--usable-console-userland)
  - [H — Hardware compatibility](#h--hardware-compatibility)
    - [H0 — First reference machine](#h0--first-reference-machine)
    - [H1 — Support matrix (2-3 machines)](#h1--support-matrix-2-3-machines)
    - [H2 — VM matrix](#h2--vm-matrix)
  - [T — Trust and security](#t--trust-and-security)
    - [T0 — Secure Boot](#t0--secure-boot)
    - [T1 — TPM 2.0](#t1--tpm-20)
    - [T2 — Measured boot](#t2--measured-boot)
    - [T3 — VM security boundary decision](#t3--vm-security-boundary-decision)
    - [Deferred Features Tracking](#deferred-features-tracking)
  - [R — Research (non-binding)](#r--research-non-binding)
    - [R0 — Rust kernel skeleton](#r0--rust-kernel-skeleton)
    - [R1 — musl and ldso experiments](#r1--musl-and-ldso-experiments)
    - [R2 — Capability IPC](#r2--capability-ipc)
    - [R3 — GUI feasibility](#r3--gui-feasibility)
  - [Change Advisory and Rollback Process](#change-advisory-and-rollback-process)
    - [When Changes Require Documentation](#when-changes-require-documentation)
    - [Rollback Strategies](#rollback-strategies)
    - [Change Notification Protocol](#change-notification-protocol)
  - [Known gaps and quick wins](#known-gaps-and-quick-wins)
  - [Completed work plans and evidence (A/B/C)](#completed-work-plans-and-evidence-abc)
    - [A — Btrfs large files and extent tree](#a--btrfs-large-files-and-extent-tree)
    - [B — OOM recovery verification](#b--oom-recovery-verification)
    - [C — Reproducible apt inputs](#c--reproducible-apt-inputs)
  - [Mapping from the previous milestone numbering](#mapping-from-the-previous-milestone-numbering)
  - [Decision log](#decision-log)
  - [Revision history](#revision-history)

## Scope and non-goals

### Quick status indicators

- **Booted in QEMU:** BIOS `pc` (SeaBIOS), UEFI `q35` (OVMF) - TCG only
- **Storage:** ATA/AHCI block transport verified; real-format Btrfs read path verified read-only via `make btrfs-test`; S1 block-level journal crash/replay verified via `make btrfs-trans-test`; S2/A2b metadata mutation (create/rename/unlink, split/merge, path-copy B-tree updates) verified on a disposable writable image via `make btrfs-mutate-test`; S3 range-based file data writes (up to 16 MiB), fsync ordering, chunked crash replay, offset overwrite, truncate, unlink, and reboot persistence verified on a disposable writable image via `make btrfs-data-test`; A3 incremental extent-tree and per-chunk block-group maintenance verified by host walks in the mutation, data, and crash gates; S4/G6 twelve-scenario durability matrix (create/update/reboot, interruptions before and after the commit point, torn-header fallback, ENOSPC/OOM, multi-chunk interruption, and corrupt superblock/data/tree rejection) verified via `make storage-crash-test`; read-only host walk via `make btrfs-fsck`, conservative single-metadata-block repair via `make btrfs-repair-test`; explicit interoperability-boundary checks via `make btrfs-interop-test`; TCG latency/throughput baseline via `make btrfs-bench-test` (KVM skipped on the measurement host and unverified); not mounted as root; the extent tree covers the SYSTEM chunk's static tree block and the NovaT mixed chunk with one ref per extent (no shared-ref/snapshot/compression support); physical power loss unverified
- **User mode:** Static binaries, ring 3 integration via `make test`
- **USB:** xHCI keyboard input and BOT/SCSI in QEMU; hotplug tested
- **Security:** Secure Boot signing and loader verification implemented and gated (T0); TPM 2.0 TIS/CRB commands are gated with `make tpm-test` (T1),
  UEFI measured boot is gated with `make measured-boot-test` (T2); physical TPM and
  firmware validation remains unverified. T3 records an offline, single-user,
  trusted-console model: no user identity, permission enforcement, secret
  storage, or protection from the host is claimed

NovaT_OS is an experimental x86-64 operating system written in C. Its committed goal
is a VM-focused system with repeatable named virtual-machine profiles, a usable
kernel shell, a verified storage path, a documented static user-mode ABI, virtual
USB input/storage support, and a signed, measured boot chain. Physical-machine
support is not a release requirement.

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
- QEMU/OVMF profiles are the primary supported environments; KVM and VirtualBox
  have explicitly recorded host-dependent evidence.
- Physical-machine support and “works on most laptops” are not committed goals.
- Static user programs now; dynamic linking is a later committed milestone.
- QEMU TCG profiles: SeaBIOS `pc`, OVMF, `q35`; KVM as a named profile.

### Personal-use release path (guidance)

This section makes the intended user outcome easier to see; it does not add a
release gate, change track status, or replace the acceptance criteria below. The
first personal-use target is a single-user, shell-centered x86-64 guest on a
documented QEMU/OVMF profile. It is not a claim of physical-PC or broad hardware
support.

A first personal-use release is an offline, single-user VM baseline. It should
let its owner:

- Create or install the guest from documented artifacts without risking unrelated
  host disks, then identify the image version and verify its integrity.
- Keep the system and personal files across reboot using a documented persistent
  storage layout. The existing G12 `/persist` data volume is useful evidence, but
  it is not by itself a persistent system root; the release workflow must state
  which state lives on each volume and how it is recovered.
- Back up and restore the guest, and recover from a failed upgrade using a tested
  rollback path without losing the prior working system or personal data.
- Use userland tools to inspect, create, copy, move, remove, and edit files, and
  build/package/install and run a documented static user program with arguments
  and environment variables.
- Reach a usable recovery shell when storage is absent, damaged, full, or
  read-only, with clear errors and no silent overwrite of user data.

The implementation path uses S5/G12 as storage and recovery groundwork, then
P6/G15 to choose and document the system-image and persistent-volume layout and
test installation, upgrade, backup, restore, and rollback. U2/G16 then validates
file tools and the user-program workflow against that same layout. G12 is
implemented, but it does not supply the persistent system root required by the
personal-use outcome. G15 can define its disk layout before G16 implementation
begins, so the two tracks may overlap after that decision. T3 records the
selected offline, single-user, trusted-console model; stronger runtime isolation
is not claimed and requires a T3 revision before the release makes new security
claims. A networked VM
should also meet the selected G14 scope; G14 is an optional extension and is not
a prerequisite for the offline VM baseline. A GUI, dynamic linking, and
physical-machine support remain outside that initial target.

### Non-goals for this roadmap

- Linux/POSIX binary compatibility, legacy 32-bit software, or a general-purpose ABI.
- SMP, NUMA, multi-architecture ports (ARM64/RISC-V).
- Formal verification, capability-based security model, microkernel/user-space servers.
- Broad PC compatibility, unlisted VM profiles, or physical laptop support.
- Performance claims without repeatable benchmarks; suspend/resume and power management.
- A package manager or general application ecosystem.
- TPM 1.2, remote attestation/quotes, and TPM-backed disk encryption.
- USB audio, video, and network class drivers.
- A Microsoft-signed shim or third-party CA chain.

### Deferred, but committed later

Each deferred item needs an owner, entry criteria, and acceptance tests before it is
scheduled. “Deferred” is not a synonym for “rejected,” and it is not a synonym for
“free.”

- **H0/H1 Physical machine validation** — optional research only; not on the VM
  release critical path.
- **U1 Dynamic linking** — after the static userland gate (U0).
- **D-NET Networking** — G14 device and protocol scope is now selected; broader
  protocols and physical networking remain deferred.
- **D-GFX Graphics** — after P2 and a VM display-device decision; a desktop GUI is
  not part of the current committed scope.
- **D-AUD Audio** — deferred; no VM audio device or user-facing audio scope selected.
- **D-BTRFS Advanced Btrfs** — compression → send/receive → snapshots → RAID →
  encryption, each only after S4 and after the previous feature is verified.

## Support policy

- Keep a known-good QEMU boot path throughout development.
- Record exact QEMU, OVMF, and toolchain versions with every test result.
- Run all automated storage and fault-injection tests against disposable VM
  images; never attach a developer's valuable disk as a writable test target.
- Treat BIOS and UEFI as separate loader environments. A BIOS success is not a
  UEFI success.
- Secure Boot test keys are for QEMU only; they are not release keys and must not
  be enrolled on physical machines.
- Mark work verified only after the acceptance criteria pass on the named
  firmware/device configuration.
- One source of truth for status: update `STATUS_MATRIX.md` when evidence changes;
  keep this roadmap to scope, ordering, and acceptance criteria.

## Critical path

```text
P0 → P1 → P2 → P3 → P4 → K0 → K1 → H2
                                      ├─ G11 VM lifecycle
                                      ├─ S5 persistent VM storage groundwork
                                      ├─ P5 guest clock/time
                                      ├─ G14 VM networking (selected e1000 profile)
                                      └─ P6/G15 image release/install (after S5)
                                                    └─ U2/G16 console userland (after layout decision)
```

Parallel work:

- `T0` depends only on P2 and the P1 signature field; run it in parallel with
  P3–K2. The signed image is required for the UEFI VM profile.
- `K2a` (ATA/AHCI) after K1 → unblocks `S0`; `S1`–`S4` then support S5.
- `K2b` (USB) after K1/P4 → enables the QEMU USB profile.
- `U0` after P2 and K1; `U1` only after the U0 gate.
- `T1`/`T2` after T0; QEMU/swtpm validation is the supported scope.
- `H2` (VM matrix) after P4 is the supported-profile baseline; H0/H1 are optional
  physical research and do not gate VM releases.
- `S5` depends on the existing block/cache and filesystem paths; select a
  standard VM disk format and partition policy before implementation.
- `P5` uses the existing timer infrastructure; G13 must test monotonic and
  wall-clock behavior across supported VM profiles.
- G14 uses Intel 82540EM e1000 (8086:100e), static IPv4 (`10.0.2.15/24`,
  gateway `10.0.2.2`) and IPv6 (`fec0::15/64`, gateway `fec0::2`), with
  Ethernet/ARP/IPv4/ICMP/UDP and IPv6/NDP/ICMPv6/UDP. QEMU user-mode networking
  provides IPv4 host reachability. IPv6 gateway connectivity is not yet a gate
  assertion. SLAAC, DHCPv6, DNS, TCP, sockets, and physical NIC support are not
  included.
- `P6/G15` depends on a chosen persistent-disk layout from S5; `U2/G16` depends
  on the root filesystem and launch path from S5.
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
| G4 User mode | `make test` | Active | Ring 3, fork/CoW, demand paging, VMA split/merge, file-backed `MAP_PRIVATE`, pipes, signals |
| G4b Concurrency and error paths | `make concurrency-test` | Active | Concurrent AHCI/cache/USB-MSC/UDP/ICMP traffic with USB HID keyboard polling, watchdog progress, counter checks, and unchanged fixtures |
| G5 Storage read | `make storage-test`, `make storage-absent-test` | Active | Raw fixture read/write through ATA PIO, bus-master DMA and AHCI, multi-chunk transfers, and block-cache assertions on `pc` and `q35`; boot with storage absent |
| G5b Btrfs read path | `make btrfs-test` | Active | Real-format Btrfs fixture mount, chunk mapping, root/FS/csum trees, metadata and data checksum verification, `ls`/`cat`/`stat` over the VFS, parser fuzzing, and corrupt/unsupported rejection without panic |
| G5c Btrfs transactions | `make btrfs-trans-test` | Active | Journal commit point, crash before apply, replay before tree validation, commit, abort, and torn-header recovery on a disposable AHCI fixture |
| G5d Btrfs data path | `make btrfs-data-test` | Active | Write/fsync ordering, crash replay, append, truncate, remount/cold-boot persistence, host-side data/checksum and extent-tree verification on a disposable writable fixture |
| G5e Btrfs host diagnostic | `make btrfs-fsck BTRFS_FSCK_IMAGE=<image>` | Active | Read-only filesystem/checksum/extent-tree and allocator walk; the same verifier runs inside G5c/G5d/G6 |
| G5f Btrfs repair, interop boundary, benchmark | `make btrfs-repair-test`, `make btrfs-interop-test`, `make btrfs-bench-test` | Active | Conservative repair of one structurally valid metadata checksum with unchanged refusal cases; documented interoperability boundary checked against fixture layout and `btrfs-progs` when available; TCG latency/throughput metrics with a KVM probe that records a skip when `/dev/kvm` is unavailable |
| G6 Storage durability | `make storage-crash-test` | Active | Twelve-scenario create/update/reboot, pre/post-commit interruption, torn-header fallback, ENOSPC/OOM, multi-chunk interruption, and superblock/data/tree corruption rejection |
| G7 Hardware | Manual, logged | Deferred | Optional physical-machine evidence; not required for VM releases |
| G8 Secure Boot | `make secureboot-test` | Active | Signed image boots; unsigned, truncated, modified, and foreign-key kernels rejected; loader and firmware enforcement exercised in OVMF |
| G8b TPM driver | `make tpm-test` | Active | Non-fatal no-TPM boot; TIS and CRB PCR read/extend and GetRandom against `swtpm` |
| G9 Measured boot | `make measured-boot-test` | Active | UEFI/OVMF firmware log plus loader PCR 4 and kernel PCR 8 events; shell dump; PCR 8 reproduces across fresh swtpm state |
| G10 USB | `make usb-test` | Active | QEMU `q35` xHCI keyboard and mass storage: controller bring-up, root-port and hub enumeration/configuration, report-protocol HID input reaching the shell, BOT/SCSI read/write/verify, hotplug, and untouched fixture. Physical USB controllers are outside the VM-only support claim. |
| G11 VM lifecycle | `make vm-lifecycle-test` | Active | On QEMU `pc` and `q35`, reach shell, issue guest reboot and shutdown, observe reset/termination, and verify graceful handling of absent storage/TPM/framebuffer devices |
| G12 VM boot and persistent data disk | `make vm-storage-test` | Active | Mount a separate raw IDE volume at `/persist`, launch `/persist/init` in ring 3, persist data across reboot/cold boot/backup copy, and reject missing, corrupt, or version-mismatched media without modification |
| G13 VM clock and time | `make vm-time-test` | Active | CMOS RTC wall clock anchored at boot and advanced by the tick, monotonic time, shell/ring-3 time reads on `pc` and `q35`, and an invalid-RTC image that boots with the wall clock disabled |
| G14 VM networking | `make vm-network-test` | Active | Intel e1000 on `pc`/`q35`, static IPv4/IPv6 configuration, ARP/ICMP IPv4 gateway reachability, UDP echo through hostfwd, shell diagnostics, and graceful no-NIC boot; IPv6 gateway connectivity remains unverified |
| G15 VM release/install workflow | `make vm-release-test` | Active | QEMU q35/OVMF/TCG release bundle, separate raw boot and `/persist` data disks, manifest verification, safe host-managed install/upgrade/rollback, and complete stopped-VM backup/restore |
| G16 Usable console userland | `make vm-userland-test` | Active | Editor create/open/edit/save, `fileutil` metadata listing (default `/persist`), copy/move/remove, shell file management, cold-boot persistence, injected `/dev/fail-read` and `/dev/fail-write` device I/O failures, shell recovery after a faulting user image, and missing/rejected/non-writable-volume recovery |

CI runs G0-G4, G1b/G1c, G4b, G5/G5b/G5c/G5d/G5f/G6, G8 Secure Boot, G8b TPM, G9 measured boot, G11-G16, and the K2b phase-2 USB
input/enumeration baseline on every push to `main` and every pull request: build and toolchain-lock check, then one job each for
`make test`, `make u0-test`, `make uefi-smoke-test`, `make uefi-map-test`, `make bootloader-test`,
`make acpi-test`, `make platform-test`, `make interrupt-test`, `make memory-test`,
`make scheduler-test`, `make concurrency-test`, `make storage-test`,
`make storage-absent-test`, `make btrfs-test`, `make btrfs-trans-test`,
`make btrfs-mutate-test`, `make btrfs-data-test`, `make btrfs-repair-test`,
`make btrfs-interop-test`, `make btrfs-bench-test`, `make storage-crash-test`,
`make tpm-test`, `make measured-boot-test`, `make usb-test`,
`make vm-lifecycle-test`, `make vm-storage-test`, `make vm-time-test`,
`make vm-network-test`, `make u1-test`, `make vm-userland-test`,
`make vm-release-test`,
and `make secureboot-test`. The host-side `make btrfs-fsck` walk is not a
separate CI job; the Btrfs transaction/data/crash gates run the same verifier
against their images. The interop gate's deterministic boundary checks run
everywhere; its external `btrfs-progs` branch records a skip when those tools are
not installed in the CI container.
G11 and G12 became CI jobs on 2026-12-15, and `make concurrency-test` joined
the matrix on 2026-12-19; their acceptance coverage is current.
`make check` runs the same matrix locally in one command (`CHECK_TARGETS`
selects a subset). Pushing a `v*` tag also runs the full matrix; the `release`
job publishes `os.img`, `kernel.elf`, the kernel binaries, and `versions.txt`
only when `build` and every `test` job pass.

## CI Test Coverage Mapping

| CI Job | Primary Gates | Secondary Checks | Fails When |
| -------- | -------------- | ------------------ | ------------ |
| build-and-check | G0 | Toolchain-lock validation | Build errors, version drift |
| reproducible-toolchain (weekly, no cache) | P0 | Snapshot apt install, lock equality | Snapshot unavailable, package resolution changes, or lock drift |
| test-qemu-bios | G1, G4 | Shell readiness, fork/CoW, demand paging, pipes, signals | BIOS shell timeout or a user-mode regression |
| user-launch-u0 | U0 | `PATH` resolution, rejected-ELF survival | Packaged launch fails or the shell dies after a bad image |
| test-q35-uefi | G2 | OVMF removable-media boot, framebuffer console | OVMF boot failure or missing console |
| acpi-fixtures | G1b | RSDP/RSDT/XSDT/MADT/TPM2/HPET parsing, malformed rejection, deterministic mutation fuzz loop | A malformed or mutated table is accepted, the parser faults, or a fuzz mutation hangs/crashes |
| platform-discovery | G1b | LAPIC/I/O APIC reporting, PCI completeness on `pc` and `q35` | Discovery incomplete or PCI device missing |
| interrupt-timers | G1c | Exception diagnostics, spurious IRQ7/IRQ15, injected keyboard, 60 s timer stress | Fatal exception, interrupt storm, or timer regression |
| u1-dynamic-link | U1 | ET_DYN relocations, `PT_INTERP`, `dlopen`/`dlsym`, `MAP_SHARED` | Dynamic-link or shared-mapping regression |
| uefi-map-faults | G3 (map mutation) | ExitBootServices retry | Malformed map recovery fails |
| bootloader-stress | G3 (all fault cases) | Short reads, signature validation | Image too large, missing sectors |
| storage-io-test | G5 (read/write) | Cache semantics, multi-chunk transfers | Block I/O errors on fixture |
| storage-absent-boot | G5 (absence) | Optional-storage boot path | Shell does not start with no block device |
| btrfs-read-test | G5b | Chunk map, tree roots, metadata/data checksums, VFS `ls`/`cat`/`stat`, parser fuzzing | Mount, read, checksum, fuzz, or rejection path fails |
| btrfs-trans-test | G5c | Journal commit point, crash replay, abort, torn header | Pre-commit state lost, replay diverges, or rollback fails |
| btrfs-data-test | G5d | File data/checksum writes, commit ordering, replay, append, truncate, reboot persistence, host fsck walk | Old state is lost before commit, replay/content/checksum verification fails |
| btrfs-repair-test | G5f | Conservative repair of one metadata checksum with full-copy verification; unchanged refusal of bad superblock/data, structural corruption, and multiple metadata failures | Repair modifies an unrepairable image or accepts an invalid tree |
| btrfs-interop-test | G5f | Fixture/layout boundary checks and, when available, external `btrfs-progs` dump-super/check/dump-tree plus standard `mkfs.btrfs` comparison | External tools or NovaT mistakenly claim general interoperability or modify an image |
| btrfs-bench-test | G5f | TCG metadata, commit, write, read, and unlink latency/throughput metrics; KVM probe with documented skip if unavailable | Benchmark markers fail, fixture verification fails, or KVM is silently claimed unavailable |
| storage-crash-test | G6 | Twelve scenarios: create/update/reboot, pre/post-commit interruption, torn header, ENOSPC/OOM, multi-chunk interruption, corrupt superblock/data/tree rejection, host fsck walk | Persistence, recovery, or safe rejection diverges from the documented behavior |
| tpm-test | G8b | No-device boot, TIS and CRB PCR read/extend and GetRandom | Missing device prevents boot, command transport fails, PCR does not change, or RNG request fails |
| measured-boot-test | G9 | OVMF firmware log, loader PCR 4, kernel PCR 8, sysfs shell dump, fresh-state PCR reproducibility | Event ordering, PCR extension/readback, shell dump, or reproducibility fails |
| memory-fault-inject | G4/K0 | Guard page, OOM handling, NX violations, VMA/`MAP_PRIVATE` behavior, heap accounting/canary, VFS/pipe/exec failure injection, post-OOM reclamation, shell survival | Fault injection or accounting check fails |
| scheduler-deadlines | K1 | PIT and LAPIC profiles, picker/deadline checks, mutex/semaphore contention, sleep ordering, priority under load, 60 s soak with keyboard/storage, watchdog | Deadline, fairness, contention, watchdog, or soak regression |
| concurrency-error-paths | G4b | Concurrent AHCI/cache/USB-MSC/network traffic, USB HID polling, UDP echo, counter integrity, watchdog, fixture hashes | A worker stalls, counters drift, an IRQ is lost, or a fixture changes |
| usb-xhci | G10 | Controller bring-up, hub/root-port enumeration, HID input, BOT/SCSI I/O, hotplug | Enumeration, input, storage, or fixture-integrity failure |
| secureboot-signature | G8 | Loader verification, OVMF key enrollment | Signed image rejected or invalid signature accepted |
| vm-lifecycle | G11 | Guest-initiated reboot/shutdown and optional-device absence on supported QEMU profiles | Guest hangs, fails to reset/terminate as expected, or optional-device absence prevents shell readiness |
| vm-storage | G12 | Separate raw IDE data volume at `/persist`, ring-3 init launch, reboot/cold-boot/copied-image persistence, and safe rejection of missing, corrupt, or version-mismatched media | Init fails to launch, data does not persist, or rejected media is modified |
| vm-time | G13 | CMOS RTC wall clock, monotonic advance, shell/ring-3 reads, invalid-RTC boot | Time fails to advance, wall clock is wrong or blocks boot, or timer scheduling regresses |
| vm-network | G14 | e1000, IPv4/IPv6 configuration, ARP/ICMP, UDP host echo, and optional NIC absence | Selected device cannot configure or pass the defined connectivity test |
| vm-release | G15 | Versioned UEFI bundle, manifest verification, 128 MiB data image, install, upgrade, rollback, and complete stopped-VM backup/restore | Install/update loses data, rollback fails, or documented artifact cannot boot |
| vm-userland | G16 | Editor save, fileutil listing/copy/move/remove, device I/O faults, shell return after a faulting image, cold-boot persistence, and non-writable/missing-volume recovery | User cannot perform basic file/program tasks, a device fault is not reported, or the shell does not recover |

**Note:** `make uefi-map-test` and `make bootloader-test` inject fault conditions;
they validate the system rejects or recovers correctly.

## F — Refinement plan

This track turns the verified VM baseline into a system that is easier to trust,
operate, and extend. It is ordered by risk and dependency: first lock down the
evidence and CI coverage (F0), then reliability (F1), userland usability (F2),
storage scale and interoperability (F3), and finally security and release
hardening (F4). F5 is a continuous quality track.

Rules for this track:

- A phase is complete only when its named gate runs in CI and the evidence is
  recorded in [STATUS_MATRIX.md](STATUS_MATRIX.md).
- Nothing here widens the committed scope of [Scope and non-goals](#scope-and-non-goals)
  without a decision-log entry.
- Prefer removing a documented gap or drift over adding a new subsystem.
- Keep the existing gate matrix green; a phase may not trade a verified property
  for a new one.

### F0 — Baseline stabilization

**State:** Implemented 2026-12-15, starting from `0242509`. The A1/A2a/A3, B,
and C work is committed. The changed gates were rerun on 2026-12-15:
`make vm-release-test`, `make vm-lifecycle-test`, `make scheduler-test`,
`make storage-absent-test`, and the host `make acpi-test` pass. The rest of the
matrix retains its last recorded evidence until the full `make check`/CI run.
The one open item is the baseline tag:
CI runs on `main`/`master` pushes, pull requests, and (since this phase) `v*`
tags, so the tag waits for a green run on the release branch rather than being
attached to a `dev` commit. Tagging itself is gated: the `release` job needs the
whole matrix.

- [x] Commit the A/B/C work: Btrfs range writes, raised budgets, extent-tree
  maintenance, OOM recovery verification, and reproducible apt inputs, together
  with their gate scripts, host verifiers, and documentation.
- [x] Add one aggregate command, `make check`, that runs the whole active gate
  matrix in a deterministic order; `CHECK_TARGETS` selects a subset.
- [x] Map every active release gate to a CI job. Added `make vm-lifecycle-test`
  (G11), `make storage-absent-test`, and `make scheduler-test`; G12 was already
  a CI job. `make test` covers G1/G4 in the same job, so no duplicate
  `smoke-test` job is added.
- [x] Create [`RELEASE.md`](../RELEASE.md) with the supported profile, artifact
  layout, install/upgrade/rollback/backup/restore commands, evidence
  requirements, and known limits. It points at
  [docs/reference/VM_RELEASE.md](reference/VM_RELEASE.md) for design detail.
- [x] Fix release-tool drift found while preparing the baseline:
  `scripts/python/vm-release.py` now requires `NVTALLOC` version 2 (matching
  `BTRFS_ALLOC_VERSION`), and the incompatible-format case in
  `make vm-release-test` claims version 3 so it stays a rejection test.
- [x] Restore the scheduler gate: `SCHEDULER_TEST` embeds `stest`, and after A3
  the full packaged archive pushed `kernel.bin` to 538,112 bytes, above the BIOS
  512 KiB staging window. The scheduler profile now packages only `u0test`, like
  the memory profile, and builds at 413,368 bytes. `make scheduler-test` passes
  (2026-12-15). Rechecked every other test profile's `kernel.bin`: the tightest
  is `STORAGE_TEST` at 517,112 bytes, still under the 524,288-byte limit.
- [x] Make the `release` job reachable: `push` now also triggers on `v*` tags,
  so a tag reruns the full matrix from the tagged commit and publishes
  `os.img`, `kernel.elf`, the kernel binaries, and `versions.txt` only if
  `build` and every `test` matrix job pass.
- [ ] Tag the baseline (`v0.2.0`) after a green CI matrix on `main`, then
  archive the tag's CI logs and `versions.txt` with the release bundle.

**Acceptance:** the full gate matrix is green on `main`; `make check` runs the
same targets locally; no active gate in [Release gates](#release-gates) is
missing from [CI Test Coverage Mapping](#ci-test-coverage-mapping); `RELEASE.md`
matches the shipped tooling; the tag points at the commit whose evidence is
archived.

### F1 — Reliability and correctness

**State:** Implemented 2026-12-18/19, starting from F0 `59b74c2`. The phase closes
the largest remaining correctness gaps in the kernel rather than adding
features. The full gate matrix is run by `make check`; the F1 additions are
`make scheduler-test` (PIT and LAPIC, contention and soak), `make
concurrency-test`, the expanded `make memory-test`, `make btrfs-fsck`, the
twelve-scenario `make storage-crash-test`, and the parser-fuzz cases in `make
acpi-test`/`make btrfs-test`.

Scheduler and synchronization:

- [x] Add mutex/semaphore contention stress, sleep/wakeup ordering, and
  priority selection under load. `make scheduler-test` adds pre-scheduler
  picker/deadline checks, post-scheduler recursive-mutex and semaphore
  contention, tick-ordered sleep wakeup, priority selection under load, and
  storage reads during the soak. Voluntary `sys_yield()` now permits switching
  to a lower-priority task; timer preemption keeps the priority guard.
- [x] Run a 60 s soak with IRQ0, keyboard input, and storage I/O active.
  `SCHEDULER_STRESS_SECONDS` defaults to 60 and the harness injects `help`
  through the monitor; the watchdog is armed and reports a forced diagnostic
  before the soak, then disarms on success or failure.
- [x] Audit preemption boundaries and blocking syscalls; fix every path that can
  sleep with a lock held. Block, cache, ATA, AHCI, xHCI, and USB-MSC entry
  points share one recursive I/O mutex; `net.c`, `ipv6.c`, and `e1000.c` share a
  separate recursive network mutex. ARP/ICMP polling releases the network mutex
  before `timer_sleep_ms`, so no polling loop sleeps with it held. Recursive
  waiter handoff clears `owner`/`depth` so a woken waiter re-acquires at depth
  one.
- [x] Extend `make scheduler-test` to both the PIT (`pc`) and LAPIC (`q35`)
  profiles and keep it a CI gate.

Memory and fault handling:

- [x] Implement real VMA policy: arbitrary grow-down mappings, split/merge on
  partial `munmap`, and file-backed `MAP_PRIVATE`. Each task carries a fixed
  32-region VMA table (no heap allocation); grow-down faults allocate zeroed
  pages, partial `munmap`/`mprotect` split and coalesce regions, and private
  file mappings receive private copies that never write back. `make test`
  exercises the ring-3 markers.
- [x] Decide and document the kernel page-table exhaustion policy (panic or
  recoverable), then test the chosen behavior. User-facing page-table
  construction failures are recoverable: `vmm_map_page` releases newly
  allocated PDPT/PD frames and returns an error, and callers propagate the
  failure (including `SIGBUS` on a user fault). Structural page-table
  corruption still panics by design. `kernel/mm/memtest.c` verifies the policy
  with deterministic `paging_test_fail_after()` injections and checks that no
  frame leaks.
- [x] Add heap fragmentation/leak accounting and a debug-build heap canary.
  `heap_get_stats_ex()` tracks live blocks/bytes, free blocks, and the largest
  free block; `heap_check_integrity()` and the canary run under `DEBUG_BUILD`
  or `MEMORY_TEST`, and `make memory-test` requires both accounting and canary
  detection markers.
- [x] Extend `make memory-test` with ENOMEM injection at VFS open/read, pipe
  creation, and the exec path. The kernel self-test injects `fail_after` at
  `task_create`, the task stack, a memfs write, the ELF image read, VFS
  open/read, pipe creation, and exec loading, and requires clean errors plus
  unchanged heap accounting.

Filesystem durability:

- [x] Promote the host `--verify-extents` walk into a first-class
  `make btrfs-fsck` diagnostic and reuse it in recovery instructions.
  `scripts/shell/btrfs-fsck.sh` wraps the read-only filesystem/checksum/extent
  and allocator walk; `make btrfs-fsck BTRFS_FSCK_IMAGE=<image>` is documented
  in the recovery procedure and the mutation/data/crash gates use the same
  verifier.
- [x] Add parser fuzzing for Btrfs and ACPI and keep every malformed fixture as
  a regression case. The ACPI host test runs a deterministic mutation loop over
  RSDP/table parsing; `BTRFS_TEST` mutates node headers/items and requires every
  mutation to be accepted or rejected cleanly. The existing malformed
  superblock, feature, node, and data fixtures remain required cases.
- [x] Extend the crash matrix: a multi-chunk write interrupted at each chunk,
  unlink under ENOSPC, truncate during OOM, and replay after each.
  `make storage-crash-test` now runs twelve scenarios: the original seven plus
  unlink/create under ENOSPC, truncate under OOM, and a three-chunk write
  interrupted after chunk 1, 2, or 3, each followed by replay and verification.
- [x] Audit EIO/ENOSPC/ENOMEM returns so files stay consistent and the shell
  survives every failure path. The crash matrix, `make memory-test`, and
  `make vm-userland-test` cover ENOSPC/OOM/device-I/O failures; failed
  mutations roll the allocator back and leave the previous generation mounted,
  and the shell answers after each injected fault.

Concurrency and error paths:

- [x] Run storage, USB, networking, and keyboard concurrently and require no
  lost IRQs, hangs, or counter drift. `make concurrency-test` boots `q35` with
  AHCI, xHCI (hub/HID/mass storage), and e1000; separate kernel workers drive
  storage, cache, USB-MSC, UDP echo, and ICMP while the shell polls USB HID
  input and the host injects `help` twice plus UDP echo traffic. The gate
  requires all workers to finish, the fixture hashes to stay unchanged, the
  echo/ping counters to advance, and the e1000 error counters not to move.
- [x] Add a watchdog/diagnostic dump on stall. `kernel/task/watchdog.c` arms a
  progress watchdog, prints the current task/phase and a forced diagnostic on
  a stall, and is exercised by `make scheduler-test` and
  `make concurrency-test`.
- [x] Audit `ioctl`, DevFS stubs, and syscall argument validation. `SYS_IOCTL`
  validates the descriptor and implements `TIOCGWINSZ` for tty descriptors;
  `madvise`, `futex`, `access`, `setpgid`, `fsync`, `pipe`, and `mmap` validate
  arguments and reject bad pointers/flags; DevFS entropy, `/dev/random`, and
  `/dev/fb` were hardened. Ring-3 regression markers cover the new paths.

**Acceptance:** scheduler/sync gate green under stress on `pc` and `q35`; no
unchecked allocation on any tested syscall path; the expanded crash matrix and
fsck walk stay green; the shell survives every injected fault. The acceptance
evidence is the full `make check` matrix (see `docs/STATUS_MATRIX.md`).

### F2 — Usability and userland

**State:** Complete for the offline VM scope: shell pipelines/redirection and
scripting, editor search/undo/staged saves with an 8 MiB round trip, the
`/persist` kernel-hosted service manager, documented persistent-root decision
and packaging path. General on-guest package installation remains deferred to
G19.

- [x] Shell: bounded command history (Up/Down), command and path/argument
  completion (Tab), `cp`, recursive `du`, bounded-depth `find`, `grep`, and
  plain-text scripts (`source`, one command per line). `make vm-userland-test`
  exercises these on `/persist` and verifies recovery-shell behavior.
- [x] Shell: pipelines with `grep -`/`cat -` consumers (up to four stages), `>`/`>>`
  redirection of captured console output, and octal `chmod` metadata updates.
  Permission metadata is not access control under the current single-user T3
  model. `make vm-userland-test` covers a three-stage pipeline over 128 KiB,
  redirection/append, chmod/stat, and recovery-shell behavior.
- [x] Multi-stage pipelines and output larger than the earlier 64 KiB capture
  buffer (the capture grows on demand up to 1 MiB; larger input is rejected with
  a diagnostic). The kernel recovery shell remains intact when the persistent
  volume is absent, rejected, or read-only.
- [x] Editor: text search, single-operation undo for insert/delete/replace,
  numbered line listing, and staged saves using a temporary file plus rollback
  backup. Reads and saves enforce the 8 MiB file limit with a growable
  mmap-backed user heap and 64 KiB buffered I/O; failed writes leave the previous
  file intact. `make vm-userland-test` covers search, undo, and rejected saves on
  exhausted/read-only storage.
- [x] Round-trip a multi-megabyte editor buffer through save/reopen and verify
  exact host-side bytes up to the supported 8 MiB cap. `make vm-userland-test`
  generates an 8 MiB 8192-line file, opens and resaves it through the editor, and
  checks exact bytes after a cold boot.
- [x] Init/service manager: `/persist/services.conf` configuration file with
  kernel-backed `service list/start/stop/restart/log`, stdout/stderr log capture
  under `/persist/log/<name>.log`, and a shutdown hook on reboot/shutdown. The
  `/persist` workflow and failure behavior are documented in
  `docs/reference/VM_STORAGE.md`, and `make vm-userland-test` exercises service
  start, list, log, stop, restart, and absent/rejected/read-only-volume recovery.
- [x] Decide the persistent-root question: keep `/persist` plus host-managed
  upgrade/rollback as the supported model. The boot image stays replaceable and
  independent; booting the system root from the persistent volume is not
  implemented and is not claimed (see `docs/reference/VM_STORAGE.md` and
  `RELEASE.md`).
- [x] Packaging: document a reproducible path for adding user programs; the
  static build/package/launch flow and `PACKAGED_USER_PROGS_EXTRA` worked example
  are in `docs/reference/USER_MODE_PROGRAMMING.md`. Signed bundles remain
  deferred until G19 is defined.

**Acceptance:** a user can edit, copy, move, inspect, run programs, and recover
from faults entirely inside the VM; `make vm-userland-test` is extended to the
new commands.

### F3 — Storage scale and interoperability

**State:** Complete for the supported single-device NovaT model, with explicit
boundaries. A2b path-copy B-tree updates replace whole-tree rebuilds; files are
capped at 16 MiB with a persistent 12 MiB verification; the extent tree is
updated incrementally for the SYSTEM chunk's static tree block and the NovaT
mixed chunk with one ref per extent; conservative host-side repair handles one
structurally valid metadata checksum; the interoperability boundary is tested
directly; and TCG benchmark numbers are recorded. KVM benchmarking could not be
measured on the development host (`/dev/kvm` permission denied) and remains
unverified. General Btrfs write interoperability remains explicitly not claimed:
shared refs/clones, snapshots, compression, and standard `btrfs check` support
are outside the implemented scope (see the decision log).

- [x] Implement A2b path-copy leaf updates and remove the global tree-item
  budget from the write path. `btrfs_pathcopy.c` descends only root-to-leaf
  paths containing changed keys, copies and journals those blocks, splits
  overfull nodes, and leaves untouched subtrees in place; `btrfs_commit.c`
  plans the self-referential root/extent layouts with reversible allocator
  checkpoints, and `btrfs_mutate.c` is reduced to high-level namespace
  operations and direct lookups. A transaction still bounds its change/block
  lists (`BTRFS_PC_MAX_CHANGES`/`BTRFS_PC_MAX_BLOCKS`, 1024 each), not a
  whole-tree item budget.
- [x] Raise the 8 MiB file cap and prove multi-megabyte writes with bounded
  memory and journal use. `btrfs_data.c` caps files at 16 MiB; each 64 KiB data
  commit is still bounded by 128 KiB extents and the per-commit journal
  budgets, and `make btrfs-data-test` verifies a persistent 12 MiB file plus the
  existing 8 MiB truncated/unlinked file with exact host-side bytes and checksums
  across replay and cold boot.
- [x] Extend extent-tree coverage to the full supported ref model and test the
  interoperability boundary rather than implying standard compatibility. The
  SYSTEM chunk's live tree block is recorded with a `TREE_BLOCK_REF` and each
  tracked chunk has its own `BLOCK_GROUP_ITEM` whose `used` matches the extent
  records; the host verifier cross-checks both chunks. Shared refs/clones and
  standard `btrfs check` interoperability are not implemented (one ref per
  extent in the non-sharing model); `make btrfs-interop-test` proves the
  documented boundary, including external `btrfs-progs` behavior when available.
- [x] Add fsck/repair. `make btrfs-repair-test` covers conservative host-side
  repair of one structurally valid metadata checksum after full-copy
  verification, and byte-unchanged refusal of a bad superblock, bad data, a
  structural tree failure, or more than one damaged metadata block. Snapshots
  and compression are explicitly deferred (decision log) rather than claimed.
- [x] Decide GPT/partition discovery, mount options, and trim/discard: the VM
  data volume is intentionally a raw unpartitioned disk and does not need them.
  These are documented as non-goals for F3 instead of implemented.
- [x] Add the throughput/latency benchmark gate and tune chunk size, journal
  batching, and the block cache only from measured evidence. `make btrfs-bench-test`
  records metadata, 4 KiB commit, 1 MiB write/read (warm and cold), and unlink
  metrics on the 100 Hz guest timer and probes KVM. TCG results were recorded
  (metadata create/unlink ~86/93 ms/op, 4 KiB commit ~102 ms/op, 1 MiB write
  ~0.21 MiB/s, 1 MiB reads ~2.8 MiB/s; one run, subject to TCG jitter); no tuning change was justified from
  TCG-only data. The KVM profile was skipped with the host reason recorded
  (`/dev/kvm` not readable/writable) and remains unverified.

**Acceptance:** a large-file gate verifies exact host-side bytes and checksums;
the extent tree agrees with the allocator after every crash scenario; the
interoperability boundary is documented and tested, not implied. These are
covered by `make btrfs-data-test`, `make storage-crash-test`,
`make btrfs-fsck`, `make btrfs-repair-test`, `make btrfs-interop-test`, and
`make btrfs-bench-test`.

### F4 — Security and release hardening

**State:** Planned and gated by a T3 revision. The current model is offline,
single-user, and trusted-console; stronger claims require a decision first.

- [ ] G17 identity and permissions, G18 secret storage/encryption, and G19
  signed release manifests, each after its T3 revision and threat review.
- [ ] Add ASLR, stack canaries, SMAP where supported, and syscall fuzzing.
- [ ] Harden release artifacts: signed manifests, key rotation, and periodic
  backup/restore drills.
- [ ] Keep H0/H1 physical-machine validation optional research, not a release
  dependency.

**Acceptance:** every new security gate has an explicit threat statement, a
documented key/identity model, and run evidence; no control is described as
present before its gate passes.

### F5 — Continuous quality

**State:** Ongoing; items are picked up alongside the phase that touches the
code.

- [ ] Enable and enforce stricter compiler warnings.
- [ ] Run static analysis (`cppcheck`/`clang-tidy`) on host tools and firmware
  shims.
- [ ] Add sanitizer builds for host-side fixture and verifier code.
- [ ] Add coverage reporting for host tests and parser fuzzing.
- [ ] Split oversized units (`kernel/shell/shell.c`,
  `kernel/fs/btrfs/btrfs_mutate.c`) along clear boundaries when touching them.
- [ ] Treat documentation drift as a bug: update `STATUS_MATRIX.md`, this
  roadmap, `AGENTS.md`, and the decision log with each change.

### Refinement sequencing

The estimates are rough, exclude review time, and assume one active engineer.

| Milestone | Content | Target |
| --- | --- | --- |
| F0 | Committed baseline, every gate in CI, `make check`, `RELEASE.md`, tag | 1 week |
| F1 | Scheduler/sync stress, VMA policy, fsck seed, crash-matrix expansion | 3-4 weeks after F0 |
| F2 | Shell, editor, init/service manager, packaging path | 3-5 weeks, parallel with F1 |
| F3 | A2b, larger files, SYSTEM-chunk extents, repair/interop boundary, benchmarks | Completed 2026-12-23 (KVM benchmark unverified) |
| F4 | G17-G19 and runtime hardening | gated by T3 revisions |

F0 is the only prerequisite for the rest. F1 and F2 can overlap once F0 is
tagged. F3 depends on F1's fsck and crash-matrix work. F4 is independent of F3
but needs a security-scope decision before any implementation.

### Explicit non-goals for this track

GUI, SMP, RAID, physical-machine certification, and general Btrfs write
interoperability stay out until a decision-log entry promotes them. They remain
tracked in [Deferred Features Tracking](#deferred-features-tracking) and
[Deferred, but committed later](#deferred-but-committed-later).

## P — Platform and boot

### P0 — Baseline and reproducible profiles

**State:** Core profiles and provenance are implemented. The Docker base image is
pinned by digest, and build dependencies resolve through a dated
`snapshot.ubuntu.com` archive pinned by `ARG UBUNTU_SNAPSHOT`, so a fresh image
build resolves the same package versions. The minimal base image has no CA
bundle, so one fixed-version `ca-certificates` bootstrap still comes from the
base image's HTTP release pocket. `toolchain.lock` records the snapshot stamp
together with the installed tools and fails on drift. Full clean-build
reproducibility (byte-identical kernel/image artifacts) is still out of scope:
timestamps and archive ordering are not normalized.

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
- [x] Pin the Docker base image by digest and record the resolved release toolchain
  in `toolchain.lock`; CI fails on drift (`make toolchain-lock-check`).
- [x] Pin apt inputs to a dated Ubuntu snapshot (or equivalent immutable package
  source), then verify a clean no-cache image build reproduces `toolchain.lock`.
  The image defaults to `UBUNTU_SNAPSHOT=20261206T152000Z`, records it at
  `/etc/novatos/apt-snapshot`, and `.github/workflows/reproducibility.yml`
  rebuilds without cache weekly and runs `make toolchain-lock-check`.

**Acceptance:** G0–G4 pass in CI on recorded versions; artifacts are retained.
Two no-cache builds from the same base digest and snapshot produce the same
`toolchain.lock` (verified 2026-12-12). Byte-identical kernel artifacts remain
separate work.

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
- [x] Maintain a list of supported VM profiles and their firmware/device topology
  in `reference/VM_MATRIX.md`.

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

### P5 — Guest clock and time

**State:** Complete. The CMOS RTC provides the boot-time wall clock and the
existing 100 Hz tick provides monotonic time; both are exposed to the kernel,
the shell, and user programs.

- [x] Use the MC146818-compatible CMOS RTC (ports `0x70`/`0x71`) as the VM clock
  source. Reads handle BCD/binary and 12/24-hour modes and the update-in-progress
  flag, and use the ACPI FADT century register.
- [x] Anchor the wall clock to the RTC once at boot and advance it with the
  monotonic tick. Expose `time_monotonic_ns()`, `time_realtime_ns()`, and UTC
  formatting; `CLOCK_REALTIME` fails when no valid anchor exists while the
  monotonic clock always works.
- [x] Add `make vm-time-test` (G13): a post-scheduler kernel self-test on `pc`
  and `q35`, shell `date`, ring-3 `/bin/timecheck`, and a fault-injected
  invalid-RTC image that must boot and keep monotonic time.

**Acceptance:** G13 passes on each supported VM profile; missing/invalid
wall-clock input is reported without blocking boot or corrupting monotonic time.
See `docs/reference/TIME.md`.

### P6 — VM image release and installation

**State:** Implemented for the personal-use VM profile and re-certified on
2026-12-12 (`make vm-release-test` passed bundle integrity, the 128 MiB data
image, install, upgrade, rollback, stopped-VM backup/restore, and UEFI boot).
Host-side bundle, install, upgrade, rollback, backup, restore, 128 MiB
data-image creation, and the q35/OVMF/TCG gate are present.
The implementation baseline is selected in
[VM_RELEASE.md](reference/VM_RELEASE.md): QEMU `q35`/OVMF/TCG with a replaceable
64 MiB FAT16 UEFI boot image and a separate raw NovaT data disk mounted at
`/persist`. The G15 gate verifies the selected 128 MiB data-disk size.

- [x] Select the reference profile and two-disk layout: replaceable UEFI boot
  image, separate NovaT `/persist` data image, and per-VM OVMF variable store.
- [x] Select a semantic version plus manifest/SHA-256 integrity contract; do not
  use the QEMU Secure Boot test key to make a release-authenticity claim.
- [x] Define safe host-managed install, stopped-VM upgrade and rollback, and
  complete backup/restore of system image, every persistent volume, firmware
  state, and VM configuration in `docs/reference/VM_RELEASE.md`.
- [x] Implement bundle and 128 MiB data-image creation/verification with overwrite
  refusal and support for the selected 128 MiB data-disk geometry.
- [x] Add `make vm-release-test` (G15) against disposable UEFI VM images to
  exercise manifest rejection, install, upgrade, rollback, backup, and restore.
- [x] Rerun G15 after the latest release-workflow hardening changes (passed
  2026-12-12).
- [ ] Decide whether to distribute signed manifests and define an offline
  release-key provisioning and verification process before making publisher
  authenticity claims.

**Acceptance:** A fresh VM can be created from the documented artifacts, upgraded
without losing user data, rolled back after a failed update, and restored from a
verified backup that includes all required boot and persistent-data artifacts.
The initial upgrade/rollback procedure may be host-managed while the VM is
stopped; it must state the required ordering and recovery steps. The G15
personal-use VM workflow is implemented and the current revision is tested by
`make vm-release-test`. Publisher
authenticity and physical-machine release support remain out of scope. See
[`docs/reference/VM_RELEASE.md`](reference/VM_RELEASE.md).

### Security Testing Matrix

| Test | Command | Status | Coverage |
| ------ | --------- | -------- | ---------- |
| T-MEMORY-FAULT | `make memory-test` | Active | Guard page, NX violation, OOM handling, invalid frame free |
| T-INVALID-ELF | `make u0-test` (partial) | Active (partial) | Zero-length/truncated image rejection with the shell surviving; corrupt headers, bad sections, and relocation overflow remain deferred |
| T-DOWNRIGHT-ATTEMPT | `user_prog/downright.c` | Planned | Kernel pointers, read user memory as kernel |
| T-SIGBUS-FLOOD | Shell test harness | Planned | Repeated SIGBUS triggers stability, no cascading faults |

**Security principles:** Fail-safe defaults, principle of least privilege, explicit resource tracking, and graceful degradation. VM gates run under TCG before any optional physical research.

## K — Kernel core

### K0 — Memory management hardening

**State:** Firmware-backed allocator, controlled OOM handling, NX/W^X enforcement,
SMEP, and post-OOM recovery are implemented. The fault-injection suite is a
release gate (`make memory-test`) and now also proves frame/page-table
reclamation after an OOM kill, the CoW-OOM path, kernel-heap allocation failure
at syscall callers (deterministic `fail_after` injection), and shell survival at
64 MiB and 32 MiB. SMAP remains deferred.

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
- [x] Post-OOM recovery: after the stack-demand and CoW SIGBUS kills the parent
  allocates and touches fresh pages, the kernel self-test injects heap
  `fail_after` failures at `task_create`, the task stack, a memfs write, and the
  ELF image read, and the harness requires the shell to answer `help`.
- [x] NX/W^X enforcement audit: mmap, mprotect and the ELF loader reject
  writable+executable regions; anonymous RW mappings carry the NX bit.
- [x] SMEP enabled when CPUID reports support; SMAP deferred until a
  `stac`/`clac` user-copy layer exists (`kernel/mm/vmm.c`).

**Acceptance:** `make memory-test` passes; OOM reaches the caller as a fault rather
than a panic; invalid user faults never panic the kernel.

### K1 — Scheduler and core services

**State:** Complete for the documented QEMU profiles. Scheduler timing,
preemption, storage-absent boot, and the 60-second scheduler stress profile pass.
`make scheduler-test` and `make storage-absent-test` are CI jobs (2026-12-15);
the scheduler profile keeps only the `u0test` package so the embedded `stest`
image stays below the BIOS 512 KiB staging window.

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

**Acceptance:** G10 passes on the named QEMU `q35` profile. Physical USB
controller validation is outside the VM-only release scope.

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
`btrfs_mutate.c` performs high-level namespace operations (`create`/`mkdir`/
`rename`/`unlink`/`chmod`) and direct lookups; `btrfs_commit.c` and
`btrfs_pathcopy.c` apply the bounded item changes with path-copy B-tree updates.
Only root-to-leaf paths containing changed keys are descended and copied into
new CoW blocks, overfull leaves/internal nodes split, empty children are removed,
and untouched subtrees stay at their existing addresses. New blocks are
journaled and the self-referential root/extent layouts are planned with
reversible allocator checkpoints, then replayed with the exact planned addresses;
after the journal commit point the FS, checksum, extent, and root-tree roots and
superblock are swapped. A failed transaction rolls the allocator back and leaves
the previous generation intact. `btrfs_alloc.c` is a NovaT append allocator whose
state block (`NVTALLOC`) lives in a reserved block of the mixed chunk and records
the allocation cursor, a persisted free list, `next_inode`, and `next_dir_index`;
frees are deferred until the transaction commits so old blocks are never reused
before the journal makes the new tree durable. `mount <dev> /disk rw` validates
that state block; a standard `mkfs.btrfs` image without it stays read-only.
`create`/`mkdir`/`rename`/`unlink` write `INODE_ITEM`, `DIR_ITEM`, `DIR_INDEX`,
and `INODE_REF` items; S3 (next section) adds file data writes and checksum-tree
pruning, and A3 updates the extent tree and per-chunk block-group accounting in
the same commit. The allocator state block remains the allocator's authority, and
unlink frees the inode's data extents.

- [x] Item insert/delete and node split/merge through path-copy updates.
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

**State:** Implemented for bounded range writes and covered by
`make btrfs-data-test`. A write is a bounded range read-modify-write: the buffer
is split into commits of at most 64 KiB of new data, and each commit expands its
range over the extents it overlaps (up to 192 KiB), reads only that range back
through the verified read path, merges the new bytes, and rewrites it as one
contiguous allocation. A run becomes one `EXTENT_DATA` item and one batched
`EXTENT_CSUM` item; a continuing append folds in its predecessor so sequential
small writes stay compact. Every 4 KiB block is journaled and hashed with
BLAKE2b-256. Replacing a range frees exactly the extents it overlaps and prunes
their checksum items through the mutation engine.
The journal commit point orders the data blocks, checksum tree, filesystem tree,
root tree, superblock, and allocator state: a crash before it leaves the previous
file intact, and a crash after it is replayed before the next mount. A write
larger than one chunk is committed chunk by chunk, so a crash leaves a durable
prefix of committed ranges.
`fsync`/`sync` is a durability barrier because every write commits synchronously.

- [x] Range writes with contiguous allocation, batched `EXTENT_CSUM`, and whole-run frees.
- [x] `fsync`/`sync` flush ordering; superblock commit and root swap.
- [x] create, append, truncate, and offset overwrite; 1 MiB, 8 MiB, and persistent
  12 MiB files (extents capped at 128 KiB and 256 per inode, files at 16 MiB).
- [x] Shell `truncate` and `sync` on a writable `/disk`; `echo` writes to `/disk`.
- [x] `make btrfs-data-test`: four boots over one disposable fixture
  (write/fsync/crash-point, replay/append/truncate/remount plus large-file and
  staged-chunk work, staged replay, final cold boot), an independent host-side
  data and checksum walk, and an allocator/generation check.

**Acceptance:** Written files survive reboot; the fsync ordering test passes.
Covered by `make btrfs-data-test`.

**Limits:** Files are capped at 16 MiB, an extent at 128 KiB, and an inode at 256
extents. Each commit records its data runs and every live tree block in the
extent tree and updates each tracked block group's `used` bytes; `NVTALLOC`
remains the allocator's authority. The extent tree covers the SYSTEM chunk's
static tree block and the NovaT mixed chunk, has one ref per extent (no snapshots,
clones, or shared-ref semantics), and the journal is not a Btrfs log tree.

**A3/A2b extent tree:** Every commit updates the extent tree with the same
path-copy engine and keeps one `EXTENT_ITEM` with an inline `EXTENT_DATA_REF`
per file extent, one `METADATA_ITEM` with a `TREE_BLOCK_REF` per live tree block
(including the static chunk-tree block in the SYSTEM chunk), and one
`BLOCK_GROUP_ITEM` per tracked chunk (SYSTEM and mixed) whose `used` is the sum
of the records in that chunk. The transaction records released/added data
extents and old/new tree blocks, walks only what it needs to seed a missing
extent tree, plans the root and extent trees against reversible allocator
checkpoints, replays the exact planned addresses, and cross-checks the records
against the allocation/free log. Writable mounts accept a missing extent tree and
seed/create it on the first commit. The fixture verifier walks the extent tree
after applied commits and checks every record, inline ref, per-chunk block-group
value, and free-range/cursor agreement; `make btrfs-mutate-test`,
`make btrfs-data-test`, and `make storage-crash-test` call it. Scope is one ref
per extent with no shared-ref semantics; shared extents, snapshots, and clones
are unsupported.

### S4 — Durability

**State:** Implemented and covered by `make storage-crash-test` (G6). The gate
drives twelve scenarios over disposable `NVTALLOC` fixtures, selecting the
scenario and boot phase through a control block in the fixture's reserved
pre-journal area (0x1F000). The host kills QEMU at each injected interruption and
independently verifies the on-disk trees, extent tree, journal state, data
checksums, and superblock generation between boots. F1 added the ENOSPC, OOM,
and multi-chunk interruption cases and reuses the read-only `make btrfs-fsck`
walk.

- [x] create/read/update/reboot cycle: three cold boots create pattern A, read it
  back and update to pattern B, then read B after another reboot.
- [x] Power-loss-like interruption matrix: interrupt before the journal COMMITTED
  header (the previous committed data survives), interrupt after it (the next
  mount replays the update), and tear the newest header (mount falls back to the
  previous applied commit).
- [x] Error-path matrix: unlink/create under ENOSPC and truncate under OOM must
  fail cleanly, preserve the previous file state, and remain replayable after a
  reboot.
- [x] Multi-chunk write interruption: a three-chunk write is stopped after chunk
  1, 2, or 3; the next mount must replay the committed prefix and verify every
  surviving byte and checksum.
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
format; and the journal is not a Btrfs log tree. `make btrfs-fsck` stays
read-only; the separate conservative repair mode (`make btrfs-repair` /
`make btrfs-repair-test`) repairs only one structurally valid metadata block
with a bad checksum after verifying the complete repaired copy, and refuses bad
superblocks, bad data, structural failures, and multiple damaged metadata blocks
without modifying the image.

### S5 — Persistent VM storage groundwork

**State:** Implemented as a VM-only persistent data volume plus a boot-time
user-mode init/launch path. The boot image and the persistent volume are separate
replaceable artifacts. This is not a persistent system root; the raw
unpartitioned disk layout is intentional, and GPT/partition discovery, mount
options, and trim/discard are explicitly out of scope for F3 because the VM
profile does not need them. The NovaT allocator/journal extensions are not
generally interoperable with other Btrfs implementations. See
`docs/reference/VM_STORAGE.md` for the layout and host-side procedures.

- [x] Select the supported VM disk interface and layout: a second raw IDE disk
  (`ahci1` on the tested `q35` profile, `ata1` on the ATA path), no partition
  table, NovaT-extended Btrfs mounted at `/persist`. Standard images without the
  `NVTALLOC` state block remain read-only.
- [x] Discover the second block device and mount it read-write at boot; a missing
  or rejected volume emits diagnostics and leaves the normal shell available.
- [x] Start the documented user-mode init path from the mounted volume: the
  packaged `/bin/persist_init` is installed as `/persist/init` on first boot,
  read back through Btrfs, and launched in ring 3 on subsequent boots.
- [x] Preserve user-created files across guest reboot, QEMU cold boot, and a
  stopped-image copy used for backup/rollback.
- [x] Define on-disk compatibility/versioning: the `NVTALLOC` magic, version,
  checksum, and chunk/free-list validation gate writable mounts; an unsupported
  version is refused without installing an init or writing user data.
- [x] Emit diagnostics and boot to the recovery shell for missing, corrupt, or
  version-mismatched volumes; the gate hashes rejected media to prove it is
  unchanged.
- [x] Use a host-managed replacement model: upgrade by replacing the boot image
  and keeping/restoring the data image while the VM is stopped; no in-guest root
  upgrade transaction is provided.
- [x] Add `make vm-storage-test` (G12) with disposable images, host-side
  persistence checks, a backup copy boot, and malformed/corruption/version cases.

**Acceptance:** `make vm-storage-test` passes: it proves the boot path discovers
and mounts the selected volume, launches a user-mode init from `/persist`,
persists files across guest reboot, cold boot, and a copied image, and enters
recovery safely when the volume is missing, corrupt, or version-mismatched.
Rejected media is verified unchanged. This does not establish a persistent
system root, physical durability, or general Btrfs interoperability; G15 remains
responsible for the host-facing install/release workflow.

**Limits:** The gate runs under QEMU/TCG on `q35`/AHCI; the `ata1` path is
supported but not exercised. The layout is a raw second disk with no GPT
discovery. The NovaT journal is not a Btrfs log tree, file writes are capped at
16 MiB per file (128 KiB per extent, 256 extents per inode), the extent tree
covers the SYSTEM chunk's static tree block and the NovaT mixed chunk with one ref
per extent, and a committed journal is replayed before the allocator version
gate, so back up a volume before pointing an older kernel at newer-format media.

### Crash Recovery Plan

#### Current State (S0–S4)

- **Persistent redo journal:** `btrfs_trans.c` writes block images and checksums to the reserved first-megabyte area, then commits with a synced header; replay runs before tree validation
- **Crash simulation:** `make btrfs-trans-test` stops at the commit point, kills QEMU, and re-boots; a torn newest header must recover from the previous commit
- **Tree mutation:** `btrfs_commit.c` and `btrfs_mutate.c` apply bounded item changes with path-copy B-tree updates (`btrfs_pathcopy.c`), CoW-allocate and journal only the modified paths, plan the root/extent trees with reversible allocator checkpoints, and commit the new roots through the journal; `make btrfs-mutate-test` proves create/rename/unlink survive remount
- **Data path:** `btrfs_data.c` rewrites a file's data ranges with BLAKE2b checksums and `EXTENT_CSUM` items, frees and prunes the replaced blocks, and commits the filesystem, checksum, extent, and root trees through the journal; `make btrfs-data-test` proves write/fsync ordering, crash replay, append, truncate, and reboot persistence
- **Durability matrix:** `make storage-crash-test` runs twelve scenarios: create/update/reboot, interruption before and after the COMMITTED header, torn-header fallback, unlink/create under ENOSPC, truncate under OOM, a three-chunk write stopped after each chunk, and corrupt superblock/metadata/data rejection. The host verifies the surviving on-disk state and the kernel verifies recovery or safe rejection on reboot
- **Host diagnostic:** `make btrfs-fsck BTRFS_FSCK_IMAGE=<image>` runs the same read-only filesystem/checksum/extent-tree and allocator walk used by the mutation, data, and crash gates; it reports and never modifies the image. `make btrfs-repair`/`make btrfs-repair-test` adds the conservative single-metadata-checksum repair path and refusal cases; `make btrfs-interop-test` tests the documented interoperability boundary
- **Recovery strategy:** A failed mutation rolls back the allocator and leaves the previous generation mounted; Btrfs superblock validated on each boot
- **Metadata consistency:** Checksums verify data integrity and the fsck walk detects tree/extent disagreement; conservative repair corrects one structurally valid metadata checksum only after full-copy verification and refuses unrepairable images unchanged

#### Durability Follow-up (Hardware)

1. [x] Implement journal persistence with a dedicated journal and replay on mount (S1).
2. [x] Add crash-injection harness: stop at the commit point, kill QEMU, replay, and test torn-header recovery.
3. [x] Define abort/rollback path for partial transactions.
4. [ ] Optional future research: validate recovery on hardware after injected
   power loss. This is outside the VM-only release scope; S4 runs under QEMU/TCG
   and does not claim physical power-loss behavior.

#### G6 Storage Crash Test Requirements

- [x] Write to fixture, reboot, verify data survives (`make storage-crash-test` scenario 1).
- [x] Inject commit interruption (kill QEMU during write; before and after the
  commit point, plus torn-header fallback; scenarios 2-4).
- [x] Corrupt image and verify safe rejection with diagnostic output (superblock,
  metadata tree, and data checksum; scenarios 5-7).
- [x] Exercise error paths and multi-chunk interruption: unlink/create under
  ENOSPC, truncate under OOM, and a three-chunk write stopped after each chunk,
  with replay and content verification (scenarios 8-12).
- [x] Document recovery procedure and the read-only `make btrfs-fsck` diagnostic
  (see below and
  [`reference/BTRFS_ONDISK_FORMAT.md`](reference/BTRFS_ONDISK_FORMAT.md) §12-13).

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
6. Run `make btrfs-fsck BTRFS_FSCK_IMAGE=<image>` for a read-only host-side
   filesystem/checksum/extent-tree and allocator walk. It reports disagreement
   without modifying the image. If the only damage is one structurally valid
   metadata block with a bad checksum, `make btrfs-repair BTRFS_FSCK_IMAGE=<image>`
   (or `scripts/shell/btrfs-fsck.sh --repair <image>`) recomputes that checksum
   in a temporary copy, requires the complete repaired copy to pass data,
   tree, extent, and allocator verification, and only then atomically replaces
   the image. Bad superblocks, bad data, structural failures, and multiple
   damaged metadata blocks are refused with the image unchanged; copy the
   diagnostic output and image for offline analysis, and do not mount a rejected
   image read-write.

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

### U1 — Dynamic linking (complete)

**State:** Implemented for the checked x86-64 ELF subset listed below.
`make u1-test` verifies a self-contained ET_DYN, a `PT_INTERP` executable with
`DT_NEEDED` through `/bin/ld.so`, runtime `dlopen`/`dlsym`/`dlclose`, and
file-backed shared mappings with `msync` and writeback on unmap. Static remains
the default build and release model. This does not claim general ELF/glibc
compatibility.

- [x] Load ET_DYN at a fixed user load bias and apply bounded
  `R_X86_64_RELATIVE` RELA entries for a self-contained PIE.
- [x] Exercise anonymous `mmap`, `mprotect`, and `munmap` from the PIE gate.
- [x] Resolve dynamic symbols and `DT_NEEDED` shared libraries, including
  checked `R_X86_64_RELATIVE`, `R_X86_64_64`, `R_X86_64_GLOB_DAT`, and
  `R_X86_64_JUMP_SLOT` RELA relocations. SysV `DT_HASH` is required; REL,
  TLS, `TEXTREL`, and unsupported relocation types are rejected.
- [x] Implement file-backed `MAP_SHARED` semantics and test shared mappings.
  Shared frames are keyed by file path and page offset; `msync` and `munmap`
  write mappings back. File-backed `MAP_PRIVATE` private-copy mappings were
  later added and are tested by `make test`.
- [x] Integrate `PT_INTERP` with `/bin/ld.so`, and implement/test `dlopen`,
  `dlsym`, and `dlclose`.

**Acceptance:** `make u1-test` requires a dynamically linked program to run
through `ld.so`, a `dlopen` test to resolve and call symbols from a shared
object, and shared-mapping tests to pass; static remains the default and
release model.

### U2 — Usable console userland

**State:** Complete for the personal-use VM profile. The shell provides `ls`,
`cat`, `stat`, `touch`, `mkdir`, `mv`, `rm`, and `exec`; static userland has
functioning file creation and truncation through `openat`, an editor, and a
`fileutil` utility with metadata directory listing, copy, move, remove, and
truncate. The `make vm-userland-test` G16 slice verifies editor
create/open/edit/save, fileutil copy and listing, shell return and built-in
file listing/move/remove, cold-boot persistence on a disposable Btrfs volume,
injected `/dev/fail-read` and `/dev/fail-write` device I/O failures, safe write
rejection on exhausted/read-only storage, recovery of the shell after a
faulting shell-launched image, and recovery-shell behavior when the volume is
missing or rejected.

- [x] Add a small line-oriented editor and file-copy utility.
- [x] Document the static build/package/launch flow; static linking remains
  the supported user-program model.
- [x] Add `make vm-userland-test` for editor save, copy, and persistence.
- [x] Map a usable initial user stack and verify opening, editing, and saving an
  existing file through the editor.
- [x] Exercise shell listing/move/remove commands in the end-to-end userland gate
  and verify the shell remains usable when the persistent volume is missing or
  rejected.
- [x] Exercise editor-save failure on exhausted and read-only volumes; verify
  shell recovery and unchanged file contents.
- [x] Add userland listing/move/remove as user programs; `fileutil ls`, `mv`,
  and `rm` are exercised by `make vm-userland-test`.
- [x] Cover broader full/read-only media error cases for copy and truncate, plus
  real device I/O failures: the gate now injects `/dev/fail-read` and
  `/dev/fail-write` read/write errors, rejects a directory as a copy source and
  a missing truncate target, and keeps checking full/read-only volume writes.
- [x] Return to the kernel shell after a shell-launched user program exits;
  `make vm-userland-test` exercises editor save, copy, shell return, and
  cold-boot persistence in one workflow. A shell-launched image that takes an
  invalid user page fault also returns to the shell instead of halting.
- [x] Add an interactive userland directory-listing interface and complete
  documented package/install examples for arbitrary user programs. `fileutil ls`
  now prints type and size metadata (defaulting to `/persist`), and
  `docs/reference/USER_MODE_PROGRAMMING.md` documents the
  `PACKAGED_USER_PROGS_EXTRA`/`EXTRA_PROGRAMS` workflow with a worked example.

**Acceptance:** A user can operate the shell, create/edit/copy/move/remove files,
and build/package/run a documented static user program without a GUI. Met by
`make vm-userland-test`; dynamic linking remains separate U1 scope and general
on-guest package installation is not implemented.

## H — Hardware compatibility

### H0 — First reference machine

**State:** Deferred optional research; not part of the VM-only release path. No
physical machine is selected or tested. The kernel supports AHCI but has no
functioning NVMe I/O path.

- [ ] Select a specific x86-64 laptop/workstation; record exact model, CPU, RAM,
  firmware vendor/version/date, recovery path, and relevant firmware settings.
- [ ] Boot the signed UEFI removable-media image with Secure Boot disabled for
  the initial pass; record the image hash and firmware boot mode.
- [ ] Reach the shell with visible console output and working keyboard. Use USB
  HID only where the controller is supported; PS/2 is an acceptable fallback.
- [ ] Record detected storage/controller types. AHCI is the current supported
  internal-disk path; NVMe is not supported yet. Internal storage detection is
  evidence only and does not authorize writes.
- [ ] Prove no internal disk is written: disconnect internal storage for the
  first boot where practical. Otherwise capture device identity and before/after
  evidence from a trusted external environment; do not rely only on intended
  read-only behavior.
- [ ] Capture serial or screen logs, firmware/device inventory, cold-boot result,
  known limitations, and whether clean reboot/power-off works (informational;
  power management is not yet a release requirement).
- [ ] If Secure Boot or physical TPM behavior is tested, document the separate
  firmware recovery procedure and do not enroll the committed test key.

**Acceptance:** Cold boot from removable media, console and input work, and
no-internal-write evidence is recorded; add a row to
`reference/HARDWARE_MATRIX.md`. Storage is reported accurately as detected,
unsupported, or verified read-only; do not imply NVMe or physical USB support
from QEMU results.

### H1 — Support matrix (2-3 machines)

**State:** Deferred optional research; not a VM release gate.

- [ ] Add machine 2, then machine 3, one at a time.
- [ ] Cold boot, warm reboot, media reinsertion, and firmware device-order changes.
- [ ] Update the hardware matrix and release notes per machine.

**Acceptance:** Every listed machine passes the H0 checklist. No broad PC
compatibility is inferred from the matrix.

### H2 — VM matrix

**State:** The QEMU TCG and OVMF profiles are CI-tested; T1/T2 provide the
`swtpm` profiles. `make kvm-test` now probes for usable KVM and runs BIOS `pc`
and OVMF `q35` boots when available. `make vm-matrix-test` runs the host-supported
profiles and records per-profile results. VirtualBox 7.2.22+ BIOS/PIIX3 baseline
and PIT/PS/2 fallback boot evidence were captured on 2026-12-06; its supplemental
ATA storage profile is not verified. See
[`reference/VM_MATRIX.md`](reference/VM_MATRIX.md) for commands, evidence, and
host-specific limitations.

- [x] `q35` profile: AHCI, xHCI keyboard, boot-tested with OVMF 128 MiB
- [x] VirtualBox 7.2.22+ BIOS profile: 128 MiB, PIIX3/440FX, IDE disk, BIOS,
  ACPI + I/O APIC + HPET enabled, PIT/PS/2 fallback variants, COM1 raw file
- [x] KVM profile gate: detects usable KVM and boots BIOS `pc` plus UEFI `q35`;
  this host exposed `/dev/kvm` but QEMU rejected it, so no KVM boot is claimed
- [x] `swtpm` profile for T1/T2 (`make tpm-test` and `make measured-boot-test`)
- [x] Additional memory sizes verified: 64, 128, 256 MiB in QEMU smoke tests
- [x] VM lifecycle basics: guest-initiated reboot and shutdown on QEMU `pc` and
  `q35`; the harness distinguishes a repeated shell boot from VM termination.
- [x] Optional-device absence: shell readiness without storage, TPM, or a
  framebuffer; require the respective absent/fallback diagnostics.

**Acceptance:** Every named profile is documented and repeatable; CI runs the subset
its runners can host. QEMU/OVMF and swtpm are gated in CI. KVM is conditionally
tested where usable. VirtualBox BIOS baseline and fallback firmware settings,
device topology, and serial output are recorded in the VM evidence document;
supplemental VirtualBox storage remains explicitly unverified. `make
vm-lifecycle-test` verifies QEMU `pc`/`q35` only. Its shutdown command uses the
QEMU `isa-debug-exit` device for deterministic process termination; it is not a
general ACPI power-management implementation.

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

**Acceptance:** `make secureboot-test` passes in Docker/OVMF, including signed-loader boot and rejection of unsigned loaders under firmware enforcement, plus fail-closed kernel signature cases. BIOS is unaffected. Physical-machine enrollment is outside the VM-only release scope.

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

### T3 — VM security boundary decision

**State:** Decided 2026-12-09. The supported release is an offline, single-user
VM with a trusted console. Ring 0/ring 3 isolation, NX/W^X, SMEP, per-task page
tables, and validated user copies are robustness boundaries, not multi-user
separation. The host, console, disk images, OVMF variable store, and TPM state
are outside the guest's protection boundary. All tasks run with stubbed
`uid`/`gid` 0, VFS mode bits do not provide an ownership model, no secret store
exists, and no attestation or anti-rollback is implemented. The threat table,
assumptions, and proposed gates are in
[`reference/SECURITY_MODEL.md`](reference/SECURITY_MODEL.md).

- [x] Decide whether the supported VM is intentionally single-user/trusted-console
  or requires isolation between users and processes: selected single-user,
  trusted console, offline.
- [x] Document the threat model, including who controls the VM host, virtual disks,
  snapshots, console, and TPM state. The model states that guest data is not
  protected from a hostile hypervisor or host.
- [x] Decide the minimum requirements for user identities, file permissions,
  privileged operations, secret storage, and recovery before implementing those
  features. Each is out of scope with entry criteria in
  [`reference/SECURITY_MODEL.md`](reference/SECURITY_MODEL.md).
- [x] Propose named implementation and test gates for anything that exceeds the
  model: G17 (identity and file permissions), G18 (secret storage and encryption
  at rest), and G19 (signed release manifests), none scheduled.

**Acceptance:** The recorded model explicitly states what the guest protects,
what it trusts, and which user/permission/secrets features are in or out of
scope. This is a design decision, not a claim that those controls exist, and no
runtime gate is added because no runtime control is claimed. Evidence:
[`reference/SECURITY_MODEL.md`](reference/SECURITY_MODEL.md).

### Deferred Features Tracking

Features deferred beyond current release scope, each with entry criteria:

| Track | Feature | Entry Criteria | Target | Blocker |
| ------- | --------- | ---------------- | -------- | --------- |
| D-BTRFS-ADV | Btrfs snapshots | S4 durability gate (met 2026-12-06); conservative repair path implemented 2026-12-23 | Post-F3 (unscheduled) | No VM data-volume need identified; requires shared-ref/subvolume and format work beyond the single-ref NovaT model |
| D-BTRFS-ADV | Compression algorithm | S4 durability gate (met 2026-12-06); conservative repair path implemented 2026-12-23 | Post-F3 (unscheduled) | No VM data-volume need identified; on-disk compressed-extent support remains deferred |
| D-BTRFS-ADV | RAID5/10 support | Single-device writes verified | Post-S4 | Block layer limits |
| D-BTRFS-ADV | Encryption layer | Secure Boot (T0) pass | Anytime | Security model first |
| D-NET | Network stack basics | P4 interrupts stable, H2 q35 tested | Post-H2 | Interrupt delivery verified |
| D-GUI | Desktop GUI | R3 feasibility decision | Post-scope-decision | No toolkit/window/input model chosen; not a current release goal |
| D-AUD | Basic audio playback | Explicit VM audio-device and user need decision | Deferred | Audio is not needed for the shell-centered VM baseline |
| D-SEC | Multi-user identity and file permissions | Named need for more than one trust domain or remote console; T3 revision | Not scheduled | G17 proposed in `SECURITY_MODEL.md`; current `uid`/`gid` are stubs and VFS modes are not an ownership model |
| D-SEC | Secret storage and encryption at rest | Defined secrecy goal that distinguishes offline media from a live hostile host; T3 revision | Not scheduled | G18 proposed; vetted entropy source and TPM sealing first |
| D-REL | Signed release manifests | Distribution beyond a locally built or trusted bundle | P6 follow-up | G19 proposed; offline key provisioning and rotation first |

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

### R3 — GUI feasibility

**State:** Research-only, no GUI is committed to the VM release scope. The current
user-facing target is a shell with serial/framebuffer console output.

- [ ] Survey the supported VM display devices and decide whether a GUI is useful
  for the project's intended users.
- [ ] Prototype a minimal window/framebuffer path only if that decision is positive.
- [ ] Record memory, input, and display-device requirements and compare their
  value against the completed G12/G15/G16 baseline.
- [ ] Promote GUI work to a committed milestone only through an explicit scope
  and acceptance-test decision.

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

Small, well-scoped items that improve correctness or remove documentation drift.
The active sequence is the [F track](#f--refinement-plan); this list holds items
that do not yet have a phase or have just been closed.

**Closed in Phase 0 (F0):**

- OOM recovery verification (B): post-OOM frame reclamation, CoW OOM,
  kernel-heap `fail_after` injection, and shell survival are verified at 64 MiB
  and 32 MiB.
- Btrfs extent-tree maintenance (A3), range writes (A1), and raised mutation
  budgets (A2a) are verified by host walks in the mutation, data, and crash
  gates.
- Reproducible apt inputs (C): the Docker image resolves from a dated Ubuntu
  snapshot and `toolchain.lock` records the stamp.
- Release-tool format drift: `vm-release.py` now requires `NVTALLOC` version 2,
  matching `BTRFS_ALLOC_VERSION`.

**Closed in F1 (2026-12-18/19):**

- Deadline-based `task_sleep_ms()`: `make scheduler-test` now asserts the
  deadline directly, including tick-ordered wakeups and the stress soak.
- The extent verifier is a first-class read-only
  `make btrfs-fsck BTRFS_FSCK_IMAGE=<image>` diagnostic.
- VMA split/merge, grow-down mappings, file-backed `MAP_PRIVATE`, heap
  accounting/canary, ENOMEM injections, parser fuzzing, and the twelve-scenario
  crash matrix are covered by the named gates.

**Pending work:**

- Map the P1 framebuffer record through the VMM direct-map alias instead of a
  huge-page overlay (P2 edge case; not scheduled).
- Fix the H0/H1 hardware matrix: document recovery paths and firmware settings
  per machine (blocked on H0 acceptance; optional research).
- Update decision-log entries with timestamps and change IDs for the audit trail.

**Documentation drift:**

- Keep `docs/archived/` clearly marked as historical; do not cite archived plans
  as current requirements.
- Keep CI job descriptions in sync with actual gate coverage (see CI Test
  Coverage Mapping); `make check` is the local equivalent.

## Completed work plans and evidence (A/B/C)

The former `docs/plans/NEXT_WORK.md` is folded into this section so the roadmap
is the single planning document. It recorded three workstreams selected after
U2/G16 and the P6/G15 re-certification (`da83e43`). All three are complete,
including the former deferred A2b redesign completed under
[F3](#f3--storage-scale-and-interoperability) on 2026-12-23.

### A — Btrfs large files and extent tree

**State:** A1, A2a, and A3 implemented 2026-12-14/15 and covered by
`make btrfs-data-test`, `make btrfs-mutate-test`, `make btrfs-trans-test`,
`make storage-crash-test`, and `make vm-storage-test`. A2b path-copy updates
were completed under F3 on 2026-12-23 and covered by the same Btrfs gates.

The original 128 KiB per-file cap had three causes, all verified in code before
the work: the whole-file read/merge/rewrite buffer in `btrfs_data.c`, a
64-entry journal, and the whole-tree rebuild budget (`MUT_MAX_ITEMS` 512 and a
128 KiB payload shared across trees). The extent tree was never loaded or
updated; allocation lived only in `NVTALLOC`.

- **A1 — range writes.** A write is split into 64 KiB commits, each expanded
  over the extents it overlaps (up to 192 KiB) and rewritten as one contiguous
  run with one `EXTENT_DATA` item and one batched `EXTENT_CSUM` item. Extents
  are capped at 128 KiB and 256 per inode; files at 16 MiB (the F3 gate verifies
  a persistent 12 MiB file). An append that continues an extent rewrites the
  merged range instead of reusing stale blocks.
  Truncate keeps extents below the new size and rewrites only the tail.
- **A2a — raised budgets.** Before A2b, `MUT_MAX_ITEMS` was raised to 1024 with
  a 256 KiB per-tree payload; the journal holds 128 entries, and the allocator
  state moved to on-disk version 2 with 250 coalesced `(start, blocks)` free
  ranges folded back into the cursor at `prepare_commit`. A2b later removed the
  whole-tree item/payload budget from the write path.
- **A3 — extent tree.** Every committed writable transaction updates the
  extent tree incrementally with the path-copy engine. Data extents get
  `EXTENT_ITEM` plus an inline `EXTENT_DATA_REF`; live tree blocks get
  `METADATA_ITEM` plus `TREE_BLOCK_REF` (including the SYSTEM chunk's static
  chunk-tree block); the SYSTEM and mixed chunks each get a `BLOCK_GROUP_ITEM`
  whose `used` is the sum of the tracked extents inside that chunk. The root and
  extent tree layouts are planned against reversible allocator checkpoints and
  replayed with the exact planned addresses; a missing extent tree is seeded on
  the first commit. A writable mount creates the root item on the first commit
  and requires `SKINNY_METADATA`.
- **Tests.** `make btrfs-data-test` boots four times and covers a 1 MiB file
  with offset overwrite/truncate/append, an 8 MiB file that is truncated and
  unlinked, a persistent 12 MiB file, and a staged final chunk of a three-chunk
  file. The host walks the filesystem, checksum, extent, and root trees after
  applied commits and validates every extent record, inline ref, per-chunk
  block-group value, overlap, free range, and cursor.
- **Scope.** The extent tree covers the SYSTEM chunk's static tree block and the
  `NVTALLOC` mixed chunk, with one ref per extent and no shared-ref semantics.
  The journal is not a Btrfs log tree, so images are not claimed to mount in
  another implementation.
  A2b (path-copy leaf updates) was completed under F3 on 2026-12-23:
  `btrfs_pathcopy.c` copies only changed root-to-leaf paths and the global
  per-tree item budget is gone.

### B — OOM recovery verification

**Result (2026-12-13).** `make memory-test` boots 64 MiB and 32 MiB profiles.
`user_prog/mtest.c` adds a CoW-OOM child (fork with a shared writable page,
exhaust every frame, write the page, require SIGBUS) and a post-OOM reclamation
check that allocates and touches eight fresh pages after each OOM kill, so a
leaked frame or page table fails the gate. OOM cases stay last in their group.

`kernel/mm/heap.c` gained a `MEMORY_TEST`-only `fail_after` countdown in
`malloc()`. `memory_heap_failure_selftest()` forces NULL at `task_create` (task
struct), `task_create` (kernel stack), a memfs `vfs_write`, and
`elf_read_image`, and requires a clean error, unchanged heap accounting, and a
working allocation afterwards. The harness opens a QEMU monitor socket, waits
for every marker, then injects `help` and requires the shell's `Commands:`
output. `MEMORY_TEST_LOW_MEMORY` overrides the second size; set it empty to run
only 64 MiB.

Verified: `make memory-test` at 64 MiB and 32 MiB with allocator, injection,
ring-3, reclamation, CoW-OOM, and shell-survival markers; `make test` also
passes. Later F1 work added heap accounting/canary checks, VFS open/read, pipe
creation, and exec injection, and made user-facing page-table construction
allocation failures recoverable (with a deterministic no-frame-leak test); see
the F1 section above. Not covered: no OOM killer, per-task reserve, or swapping;
32 MiB is a tighter gate than the 24 MiB boot-contract floor; structural
page-table corruption still panics.

### C — Reproducible apt inputs

**Result (2026-12-12).** The Docker image installs from `snapshot.ubuntu.com` at
`UBUNTU_SNAPSHOT=20261206T152000Z` instead of the live archive, records the
stamp at `/etc/novatos/apt-snapshot`, and writes it to `toolchain.lock` as
`apt_snapshot=`. The minimal base image has no CA bundle, so
`ca-certificates=20260223` is bootstrapped by version from the base image's
release pocket before switching to the HTTPS snapshot; re-validate that version
on a digest bump. A missing or malformed `UBUNTU_SNAPSHOT` fails the build.

`make toolchain-lock` refuses to run outside the pinned image, and
`check-toolchain-lock.sh` compares the snapshot field only inside it. Two
independent no-cache builds produced identical lock files, and the snapshot
image's 253 dpkg package/version entries matched the earlier live-archive image.
`.github/workflows/reproducibility.yml` rebuilds without cache weekly and runs
the lock check. Not covered: byte-identical kernel/images, a mirrored snapshot,
and automated snapshot-bump pull requests.

## Mapping from the previous milestone numbering

| Previous | Now |
| -------- | --- |
| Milestone 0 — baseline | P0 |
| Milestone 1 — boot contract | P1 |
| Milestone 2 — UEFI path | P2 |
| Milestone 3 — discovery/console | P3 |
| Milestone 4 — interrupts | P4 |
| Milestone 5 — memory | K0 |
| Milestone 6 — VM devices | K2a/K2b + H2 |
| Milestone 7 — core services | K1 |
| Milestone 8 — user programs | U0 |
| Milestone 9 — storage | S0–S5 |
| Milestone 10 — VM compatibility | H2 |
| — | T0–T2 (new) |
| — | R0–R2 (new, non-binding) |

## Decision log

Entries are ordered newest first. They record decisions and plans as of their
dates; they are not a current implementation-status table. Later entries
clarify or supersede earlier plans, while `STATUS_MATRIX.md` remains the source
of truth for what is implemented and tested.

| Date | Decision |
| ---- | -------- |
| 2026-12-23 | Completed F3 within the single-device NovaT model. Replaced whole-tree metadata rebuilds with path-copy B-tree updates (`btrfs_pathcopy.c` plus the `btrfs_commit.c` transaction engine) and reversible allocator planning checkpoints for the root/extent trees; `btrfs_mutate.c` is now high-level namespace operations and direct lookups. Added conservative host-side repair (`make btrfs-repair`/`make btrfs-repair-test`): one structurally valid metadata checksum may be recomputed in a temporary copy only after full data/tree/extent/allocator verification, while bad superblocks, bad data, structural failures, and multiple damaged metadata blocks are refused with the image unchanged. Added the interoperability-boundary gate (`make btrfs-interop-test`) which proves the documented boundary, exercises standard `btrfs-progs` dump-super/check/dump-tree and `mkfs.btrfs` comparison when available (skipping that branch when absent), and does not claim general Btrfs compatibility. Added `make btrfs-bench-test`: TCG baseline measured metadata create/unlink ~86/93 ms/op, 4 KiB commit ~102 ms/op, 1 MiB write ~0.21 MiB/s, 1 MiB warm/cold read ~2.78/2.86 MiB/s, 1 MiB unlink ~110 ms (one run, subject to TCG jitter); KVM was skipped with the recorded `/dev/kvm` permission reason, so KVM remains unverified. No chunk-size, journal-batching, or block-cache tuning change was made because TCG-only evidence did not justify one. Snapshot/compression remain deferred and explicit non-goals for the VM data volume. |
| 2026-12-23 | Fixed F3 storage scope decisions for the raw VM data volume: GPT/partition discovery, mount options, and trim/discard are intentionally out of scope because the VM profile uses a raw second disk and does not need them. Shared-ref/clone/snapshot semantics and compression remain deferred; the supported model keeps one ref per extent and `NVTALLOC`/NovaT journal extensions stay NovaT-specific. |
| 2026-12-22 | Completed F2 and started F3. Kept the service manager kernel-hosted rather than adding a userland PID 1: `/persist/services.conf` configures up to four ring-3 services with stdout/stderr captured to `/persist/log/<name>.log`, managed by shell `service list/start/stop/restart/log` and stopped on reboot/shutdown; it stays inactive when `/persist` is absent, rejected, or read-only. Editor keeps the 8 MiB limit with a growable mmap-backed user heap and 64 KiB buffered I/O; shell pipelines support four stages and capture up to 1 MiB. For F3, raised the writable file cap to 16 MiB and verified a persistent 12 MiB file with exact host bytes/checksums; extended the extent tree to the SYSTEM chunk's static tree block and per-chunk block-group items. Whole-tree rebuild (A2b), shared-ref semantics, repair, snapshots, compression, partition discovery, broader benchmarks, and general Btrfs interoperability remain open. |
| 2026-12-15 | Started the F refinement track and completed F0. `make check` runs the full active gate matrix, with `CHECK_TARGETS` for a subset. CI now includes `vm-lifecycle` (G11), `vm-storage` (G12), `scheduler-test`, and `storage-absent-test`; `make test` continues to cover G1/G4. Added root `RELEASE.md` for the host-managed q35/OVMF/TCG baseline. Fixed release-tool drift: the release manifest and `vm-release.py` now require `NVTALLOC` version 2, matching `BTRFS_ALLOC_VERSION`; the incompatible-format case claims version 3. The new scheduler job exposed a post-A3 BIOS staging-window regression (`SCHEDULER_TEST` plus the full archive reached 538,112 bytes), so the scheduler profile now packages only `u0test` and builds at 413,368 bytes; every other profile still fits (tightest: `STORAGE_TEST` at 517,112 bytes). Made the previously unreachable `release` job trigger by adding `v*` tag pushes to the workflow, so a tag reruns the matrix and publishes artifacts only when it passes. The baseline tag waits for a green `main` CI run because CI does not run on `dev` pushes. |
| 2026-12-15 | Completed Btrfs A3 (extent tree): each committed writable transaction rebuilds the extent tree from the new filesystem tree and allocator log. Data extents get an `EXTENT_ITEM` with an inline `EXTENT_DATA_REF`; live tree blocks get `METADATA_ITEM` with a `TREE_BLOCK_REF`; the mixed chunk gets one `BLOCK_GROUP_ITEM` whose `used` is the sum of tracked extents. The planner allocates the root tree first, iterates the extent tree's own block count with real addresses to a fixed point, then builds both trees from preallocated blocks and checks the records against the allocation/free log. Writable mounts create the root item on the first commit and require `SKINNY_METADATA`. The host `--verify-extents` walk runs in the mutation, data, and crash gates after applied commits and checks every record, inline ref, block-group value, and free-range/cursor agreement. Scope is the `NVTALLOC` mixed chunk with one ref per extent; snapshots, the SYSTEM chunk, and general Btrfs interoperability remain out of scope. |
| 2026-12-14 | Completed Btrfs A1 (range writes) and A2a (raised budgets): a write is split into 64 KiB commits, each expanded over the extents it overlaps (up to 192 KiB) and rewritten as one contiguous run with one `EXTENT_DATA` item and one batched `EXTENT_CSUM` item. Extents are capped at 128 KiB and 256 per inode, and files at 8 MiB; an append that continues an extent rewrites the merged range instead of merging stale blocks. The allocator state moves to on-disk version 2 (250 coalesced `(start, blocks)` free ranges, folded back into the cursor at `prepare_commit`), and the journal holds up to 128 entries. `make btrfs-data-test` now boots four times and covers a 1 MiB file with an offset overwrite/truncate/append, an 8 MiB file that is truncated and unlinked, and a staged final chunk of a three-chunk file. Path-copy leaf updates (A2b) remain deferred. |
| 2026-12-12 | Completed the P0 reproducibility item: the Docker image resolves build packages from `snapshot.ubuntu.com` at `UBUNTU_SNAPSHOT=20261206T152000Z` instead of the live archive, writes the stamp to `/etc/novatos/apt-snapshot`, and `toolchain.lock` records it as `apt_snapshot=`. The minimal base image has no CA bundle, so `ca-certificates=20260223` is bootstrapped by version from the base image's release pocket before switching to the HTTPS snapshot. `make toolchain-lock` now refuses to run outside the pinned image, and `check-toolchain-lock.sh` compares the snapshot only inside it. `.github/workflows/reproducibility.yml` rebuilds without cache weekly and runs the lock check. Two independent no-cache builds produced identical locks; kernel/image bytes are still not normalized. |
| 2026-12-12 | Completed U2/G16 and re-certified P6/G15. U2 adds `fileutil` metadata listing (default `/persist`), test-only `/dev/fail-read`/`/dev/fail-write` device I/O fault injection, shell recovery after a faulting shell-launched image, and a documented `PACKAGED_USER_PROGS_EXTRA` → `EXTRA_PROGRAMS` packaging path for arbitrary static programs. Invalid user memory faults now terminate through `sys_exit(128 + signal)`, so a shell-launched program returns to the shell and forked children keep SIGSEGV/SIGBUS statuses; kernel faults still panic. `make MINIMAL=1` now builds and boots to the front page before halting, but remains a non-interactive early-boot profile. |
| 2026-12-09 | Completed T3: the supported release is an offline, single-user VM with a trusted console. Ring 0/ring 3 isolation, NX/W^X, SMEP, per-task page tables, and validated user copies are robustness boundaries, not multi-user separation. The host, console, disk images, OVMF variable store, and TPM state are outside the guest's boundary; all tasks have stubbed `uid`/`gid` 0; VFS mode bits do not provide an ownership model; no secret store, encryption at rest, attestation, anti-rollback, or release-publisher authentication is claimed. `docs/reference/SECURITY_MODEL.md` records the threat table, operating assumptions, out-of-scope list, and proposed gates G17 (identity/permissions), G18 (secret storage/encryption), and G19 (signed manifests); none is scheduled, and any revision trigger requires a T3 update before implementation. |
| 2026-12-08 | Clarified the personal-use release path: G12 is completed persistent-data-volume groundwork, not a persistent system root; G15 must define the supported boot/system and data-volume layout plus complete backup/restore coverage; G16 validates userland against that chosen layout. The initial target is an offline single-user VM; the selected G14 network profile is an optional extension. Physical-machine support remains separate, and T3 must document the runtime trust model before making security claims. |
| 2026-12-08 | Completed P5/G13 with `make vm-time-test`: the CMOS RTC is read once at boot (torn-read retry, BCD/binary and 12/24-hour decode, FADT century register) and anchored as UTC, then advanced by the existing 100 Hz tick. `CLOCK_REALTIME` returns -1 without a valid anchor while `CLOCK_MONOTONIC`/`RAW`/`BOOTTIME` always advance; the shell `date` prints both, and the packaged `/bin/timecheck` re-checks the ABI in ring 3. The gate boots `pc` and `q35` plus a `VM_TIME_TEST_RTC_FAULT=1` image that must log an unavailable RTC, keep monotonic time, reach the shell, and skip the wall-clock checks. There is no NTP, timezone, paravirtual clock, or RTC write path, and the wall clock can drift over long runs. |
| 2026-12-08 | Selected G14's Intel 82540EM e1000, static `10.0.2.15/24` and `fec0::15/64`, plus kernel-only ARP/IPv4/ICMP/UDP and NDP/IPv6/ICMPv6/UDP. The gate verifies IPv4 hostfwd traffic and IPv6 configuration; QEMU SLIRP IPv6 connectivity is not yet asserted. No TCP, DHCP/DHCPv6, DNS, user socket ABI, or physical-hardware claim. |
| 2026-12-08 | Completed S5/G12 with `make vm-storage-test`: a second raw IDE disk is mounted read-write at `/persist`, the packaged `/bin/persist_init` is installed as `/persist/init` on first boot and launched in ring 3 from the volume on that and later boots, and data survives guest reboot, cold boot, and a stopped-image copy. The raw layout keeps the boot image and data image independent, so backup/upgrade/rollback is a host-side file replacement while the VM is stopped. The `NVTALLOC` magic/version/checksum and chunk/free-list validation gate writable mounts; a corrupt or version-mismatched volume is rejected without modification and boot returns to the recovery shell. No GPT discovery, persistent system root, in-guest upgrade transaction, or general Btrfs write interoperability is claimed, and a committed journal is replayed before the version gate, so back up before pointing an older kernel at newer-format media. |
| 2026-12-06 | G11 lifecycle is a QEMU `pc`/`q35` gate. Guest reboot uses the 8042 reset request; the test-only shutdown path uses QEMU `isa-debug-exit` for deterministic host termination. This validates VM harness lifecycle behavior, not physical ACPI power-off. |
| 2026-12-06 | H2 uses host-conditional VM profiles: TCG/swtpm remain runnable in CI; KVM must pass an actual QEMU accelerator probe before a boot is claimed; VirtualBox runs on the host. A present `/dev/kvm` alone is not KVM evidence. |
| 2026-12-06 | Set the committed target to VM-only and proposed a staged VM usability plan: G11 lifecycle, S5/G12 as a persistent-system-disk goal, P5 clock/time (G13), and G14 networking after device/protocol selection. H0/H1 physical validation is optional research, not a VM release dependency. The later G12 implementation did not deliver a persistent system root; see the 2026-12-08 completion entry. |
| 2026-12-06 | Expanded the proposed VM usability plan: the initial G12 target included boot-to-root, user-mode startup, recovery-shell behavior, and upgrade/rollback data preservation; added G15 image install/release/backup workflow, G16 shell-centered userland tools, T3 security-boundary decision, and R3 GUI feasibility research. These G12 items were planned acceptance, not completed behavior; the 2026-12-08 entry records the implemented `/persist` data-volume scope. GUI and runtime security mechanisms remain uncommitted pending explicit scope/threat decisions. |
| 2026-12-06 | Added planned G11 VM lifecycle basics: guest reboot/shutdown and successful shell startup when optional storage, TPM, or framebuffer devices are absent. At the time this plan was recorded, the dedicated `make vm-lifecycle-test` target was not yet available; it was later implemented and remains outside CI. This is VM-focused scope, not a physical-laptop support claim. |
| 2026-12-06 | Completed S4/G6 with `make storage-crash-test`: the kernel selects one of seven scenarios and a boot phase from a control block in the fixture's reserved pre-journal area (0x1F000), and the host kills QEMU at each interruption point and re-checks the image between boots. Scenarios cover the create/read/update/reboot cycle; interruption before the COMMITTED header (previous data survives, no replay); interruption after it (next mount replays); a torn newest header (fallback to the previous applied commit); and safe rejection of a corrupt superblock, data block, or metadata tree block with diagnostics. The crash hook writes and syncs journal entries before stopping, and corrupt-data detection relies on the existing BLAKE2b `EXTENT_CSUM` check. Physical-media writes remain gated by the `NVTALLOC` state block, so standard and physical images stay read-only; hardware power-loss validation stays under H0/H1. (F1 later expanded the matrix to twelve scenarios, adding ENOSPC/OOM, multi-chunk interruption, and the read-only `make btrfs-fsck` walk.) |
| 2026-12-06 | Completed T2/G9 for UEFI/OVMF: loader measures the authenticated kernel into PCR 4, the kernel extends PCR 8 and appends the TCG2 event, and the shell/serial expose a bounded log; fresh-state PCR reproducibility is tested with swtpm. BIOS and physical firmware remain unverified. |
| 2026-12-05 | Completed S3 with a bounded read-modify-write data path: `btrfs_data.c` reads the current file back through the verified read path, merges the new bytes, allocates 4 KiB data blocks, writes each block to the journal, hashes it with BLAKE2b-256, and adds `EXTENT_CSUM` items; `btrfs_mutate.c` now also rebuilds the checksum tree, prunes checksums for freed data ranges, and updates both FS and checksum root items in one transaction. The journal commit point orders data blocks, checksum tree, filesystem tree, root tree, superblock, and allocator state; a crash before it leaves the previous file intact, a crash after it is replayed before the next mount. `fsync`/`sync` is a durability barrier because writes commit synchronously. Added `make btrfs-data-test`: three boots (write/fsync/crash-point, replay/append/truncate/remount, final cold boot), a host-side data/checksum walk, and allocator/generation checks. Writes are bounded to 128 KiB per file (32 data blocks); the extent tree is still not updated. |
| 2026-12-04 | Completed S2 with a rebuild strategy: the mutation path collects a tree's items in key order, applies insert/replace/delete in memory, repacks leaves and internal nodes bottom-up with greedy packing (splits and merges), CoW-allocates and journals every new block, and only then swaps the FS/root-tree roots and superblock. A failed transaction rolls back the allocator so the previous generation stays mounted. Allocation state is a NovaT `NVTALLOC` block in the mixed chunk (cursor, persisted free list, `next_inode`, `next_dir_index`), so only images carrying it mount read-write. S2 is metadata-only: data writes, extent-tree updates, and checksum-tree pruning remain S3. |
| 2026-12-03 | S1 uses a NovaT block-level redo journal in Btrfs's reserved first megabyte, not a Btrfs log tree: a synced COMMITTED header is the commit point and replay is idempotent. File-level durability still requires S2/S3 to journal tree and data updates. |
| 2026-12-02 | S0 reads the real Btrfs on-disk format and rejects anything it cannot verify: one device, single-copy chunks, 4096-byte sectors/nodes, BLAKE2b-256, no compression/encryption, and only `MIXED_BACKREF`/`MIXED_GROUPS`/`EXTENDED_IREF`/`SKINNY_METADATA`/`NO_HOLES` incompatible bits. Unsupported or corrupt images fail at mount with diagnostics rather than being partially read, and data sectors are checked against `EXTENT_CSUM` before any byte is returned. |
| 2026-12-02 | Keyboard layout is a runtime selection (`keymap us / fr`) shared by the PS/2 and USB HID paths. HID usage IDs are treated as physical positions and translated through the same tables; the 8-bit console font maps accented keys to their ASCII base letter, and AltGr supplies the French number-row characters. Only US QWERTY and French AZERTY are implemented. |
| 2026-11-26 | K2b phase 2 reuses the PS/2 ring instead of adding a second input path: the xHCI driver switches a boot keyboard to boot protocol, configures its interrupt-IN endpoint, arms one transfer at a time, and `usbhid.c` injects translated usages through `keyboard_inject_char()`. The shell polls the controller through a keyboard poll hook, so no new task or IRQ path is needed. `make usb-test` uses `-nodefaults` so the USB keyboard is the only input source; PS/2 coverage stays in `make interrupt-test`. |
| 2026-11-26 | Fixed initial kernel-task stack alignment: the heap guarantees only 8-byte alignment, so a kernel task could start with `rsp % 16 == 0` instead of the SysV entry value `8`; aligned SSE spills in variadic helpers such as `serial_printf()` then raised #GP. Task creation now aligns the stack top to 16 bytes and leaves the normal 8-byte entry gap. |
| 2026-11-25 | K2b phase 1 keeps xHCI polled: the controller's interrupt enable and the interrupter's IE bit stay clear because the kernel has no IOAPIC/MSI path yet, and command/transfer waiters drain the event ring directly. MMIO is mapped uncached at the direct-map alias, DMA frames come from `paging_alloc_frame()`, and port registers are addressed from the operational base (`CAPLENGTH + 0x400`), not from BAR0. |
| 2026-11-23 | K2a maps the AHCI ABAR uncached at its direct-map alias in the kernel half instead of identity-mapping it, so user address spaces never inherit a supervisor MMIO mapping. Bus-master IDE PRD entries stay 32-bit, so buffers whose physical range exceeds 4 GiB are rejected rather than truncated. The storage self-test writes only fixture LBAs 1024–1039 and the host verifies the read-only sectors are unchanged. |
| 2026-11-19 | P4 centralizes interrupt completion in a C dispatcher (`exception_dispatch`/`irq_dispatch`): the dispatcher preserves the full register frame, sends slave-then-master PIC EOI (or LAPIC EOI), and owns per-IRQ and spurious counters. Spurious detection is limited to IRQ7/IRQ15 through the PIC in-service register so software `int $0x20` yields remain valid. |
| 2026-11-19 | P4 marks vectors 3/4/5 as DPL3 gates, gives #DF an IST1 stack and NMI an IST2 stack, and treats vectors 8, 10–14, 17, 21, 29, and 30 as error-code exceptions. Vector 17 (#AC) previously consumed a fake error code and misaligned every later frame. |
| 2026-11-19 | P4 selects the LAPIC timer only on the q35 profile (host bridge 8086:29c0) after a CPUID APIC check and PIT-based calibration; `pc` keeps the PIT. `sys_yield()` still reschedules through `int $0x20` but no longer advances the wall-clock tick counter. |
| 2026-11-18 | ACPI discovery validates RSDP/RSDT/XSDT checksums and lengths, rejects malformed MADT entries without looping, stores interrupt-source overrides, and parses TPM2/HPET for reporting only; interrupt delivery remains on the PIC until P4. |
| 2026-11-18 | The framebuffer console packs pixels as BGR (5-6-5/5-5-5 for 16/15 bpp) because the handoff record carries no pixel-order field; a pixel-order field is deferred until a reference machine needs it. |
| 2026-11-18 | The BIOS loader loads the GDT after the last firmware call and makes the protected-mode far jump the first post-`cr0` instruction; firmware `INT 10h` in a VBE graphics mode leaves its own GDT in GDTR, which faults the jump. |
| 2026-11-17 | C monolithic kernel is the shipping implementation; Rust remains a non-binding research track. |
| 2026-11-17 | BIOS and UEFI are both release-tested loader profiles. |
| 2026-11-17 | Writable Btrfs is committed (single device, metadata and data); snapshots, compression, RAID, encryption, and send/receive are deferred advanced features. |
| 2026-11-17 | Static userland is the release model; dynamic linking is deferred but committed (U1). |
| 2026-11-17 | Physical goal is a 2-3 machine support matrix, added one machine at a time. |
| 2026-11-17 | Committed USB classes: xHCI, hubs, HID keyboard (boot and report), mass storage (BOT/SCSI); audio/video/network classes are non-goals. |
| 2026-11-17 | Secure Boot uses project-owned keys, setup-mode enrollment, documented recovery, no shim; the loader verifies the kernel image. |
| 2026-11-17 | Measured boot is local (PCR extend/read and event log); remote attestation and TPM 1.2 are out of scope. |

## Revision history

Entries are ordered newest first and summarize changes to this roadmap. They do
not replace the implementation and test evidence in `STATUS_MATRIX.md`.

| Date | Changes |
| ---- | ------- |
| 2026-12-23 | Completed F3 within the single-device NovaT model: A2b path-copy B-tree updates and reversible root/extent planning replaced whole-tree rebuilds; added conservative host-side single-metadata-checksum repair with full-copy verification and unchanged refusal cases; added interoperability-boundary testing (including optional external `btrfs-progs` checks) and a TCG benchmark gate with a KVM probe that recorded a permission-denied skip; documented GPT/partition/mount-option/trim as explicit out-of-scope decisions for the raw VM data volume and kept snapshots/compression deferred; added `btrfs-repair-test`, `btrfs-interop-test`, and `btrfs-bench-test` to CI and `make check`. General Btrfs interoperability is still not claimed. |
| 2026-12-22 | Completed F2 and advanced F3. F2 adds four-stage shell pipelines, growable capture up to 1 MiB, an 8 MiB editor open/resave round trip with exact host bytes, and the kernel-hosted `/persist` service manager (`services.conf`, `service list/start/stop/restart/log`, log capture, reboot/shutdown hook). F3 raises the writable file cap to 16 MiB with a persistent 12 MiB data/sum verification and records the SYSTEM chunk's static tree block plus per-chunk block groups in the extent tree. A2b path-copy updates, shared-ref semantics, repair, snapshots, compression, partition discovery, and broader benchmarks remain open; general interoperability is not claimed. |
| 2026-12-19 | Completed F1 (reliability and correctness). Scheduler/sync: `make scheduler-test` now runs PIT (`pc`) and LAPIC (`q35`), picker/deadline assertions, recursive-mutex and semaphore contention, tick-ordered sleep wakeups, priority under load, storage reads, a 60 s soak with monitor-injected keyboard input, and the stall watchdog. Added one recursive I/O mutex shared by block/cache/ATA/AHCI/xHCI/USB-MSC and a separate recursive network mutex released before polling sleeps. Memory: per-task VMA table with grow-down faults, partial `munmap`/`mprotect` split/merge, file-backed `MAP_PRIVATE`, recoverable user page-table allocation failures, heap accounting/canary checks, and ENOMEM injection at VFS open/read, pipe creation, and exec. Durability: `make btrfs-fsck BTRFS_FSCK_IMAGE=<image>` runs the read-only verifier, Btrfs/ACPI parsers have deterministic mutation fuzzing, and `make storage-crash-test` expands to twelve scenarios (ENOSPC unlink/create, OOM truncate, and three-chunk interruption at each chunk). Concurrency: `make concurrency-test` drives AHCI/cache/USB-MSC/UDP/ICMP concurrently with USB HID polling, watchdog progress, counter checks, and unchanged fixtures. Ring-3 regression markers cover `ioctl`/DevFS/syscall argument validation. Test profiles whose gates need no packaged programs keep only `u0test`/their required binary to stay under the BIOS 512 KiB staging window. |
| 2026-12-15 | Added the F refinement track (F0-F5) and its sequencing table, and folded the completed A/B/C workstreams into [Completed work plans and evidence](#completed-work-plans-and-evidence-abc) so this roadmap is the single planning document; `docs/plans/NEXT_WORK.md` is removed. Completed F0: `make check` aggregate target, G11/G12/scheduler/storage-absent CI jobs, root `RELEASE.md`, the `NVTALLOC` version-2 fix in the release tooling, and the scheduler-profile archive trim that keeps the `SCHEDULER_TEST` image below the BIOS staging window. The changed gates were rerun on 2026-12-15. The baseline tag remains pending a green `main` run. |
| 2026-12-12 | Completed the P0 reproducibility item: apt installs now resolve from a dated Ubuntu snapshot pinned by `UBUNTU_SNAPSHOT`, the stamp is recorded in the image and in `toolchain.lock`, and a weekly no-cache CI workflow verifies the lock. P0 is fully checked; byte-identical kernel artifacts remain out of scope. |
| 2026-12-09 | Decided T3 and added `docs/reference/SECURITY_MODEL.md`: the supported release is an offline, single-user VM with a trusted console. The document records the decision, assets, trust boundaries, what the guest does and does not protect, operating assumptions, explicitly out-of-scope features, and proposed gates G17–G19. Updated the T3 checklist/acceptance, personal-use guidance, security indicator, deferred-feature tracking, and status matrix. No runtime control or gate claim is added. |
| 2026-12-08 | Completed the personal-use G15 workflow: release manifests now include source/build provenance and the required NVTALLOC format, and install/upgrade/rollback validate the data-volume marker before changing the boot image. Added an incompatible-format rejection case to `make vm-release-test`; G16 is active with partial userland coverage. |
| 2026-12-08 | Prepared G15/P6 implementation baseline in `docs/reference/VM_RELEASE.md`: selected q35/OVMF/TCG, separate replaceable FAT16 UEFI boot image and raw `/persist` data disk, SHA-256 manifest, stopped-VM upgrade/rollback, and complete backup/restore including OVMF state/configuration. Marked the 128 MiB data geometry and signed-manifest key process as unverified/open implementation work; G15 remains planned. |
| 2026-12-08 | Recorded completion of G12 as a persistent `/persist` data volume rather than a persistent system root, completion of G13, and selection and activation of the G14 e1000 network profile. G15/G16 remain planned. |
| 2026-12-08 | Added personal-use outcome guidance and its relationship to G12, G15, G16, G14, and T3; corrected VM test coverage descriptions to distinguish local G11/G12 gates from current CI jobs; clarified that G15 backup/restore covers the boot artifact and all persistent data. |
| 2026-12-06 | Implemented G11 `make vm-lifecycle-test`: guest reboot/shutdown on QEMU `pc` and `q35`, plus no-storage, no-TPM, and no-framebuffer shell fallback assertions. The QEMU shutdown profile uses `isa-debug-exit`; physical ACPI power-off is not claimed. |
| 2026-12-06 | Implemented H2 VM matrix tooling: added `make kvm-test` with a usable-accelerator probe and BIOS/UEFI boots, plus `make vm-matrix-test` for host-dependent PASS/FAIL/SKIP evidence. Captured VirtualBox 7.2.22+ BIOS/PIIX3 baseline and PIT/PS/2 fallback boots; this WSL host's `/dev/kvm` cannot initialize and no KVM boot is claimed. Documented that supplemental VirtualBox storage is unverified. |
| 2026-12-03 | Completed S1: `btrfs_trans.c` is a block-level redo journal in the reserved first megabyte, with a synced COMMITTED header as the commit point, idempotent replay before tree validation, per-entry checksums over target/length/payload, and alternating header slots for torn-write recovery. Added `make btrfs-trans-test` (G5c), which kills QEMU after commit but before apply, verifies the pre-commit state, requires replay on the next boot, and covers commit, abort, and torn-header fallback. The journal is not a Btrfs log tree and file-level writes remain S2/S3 work. |
| 2026-12-02 | Completed S0 against the real on-disk format: superblock at `0x10000`, system chunk array, 101-byte node header, 17-byte keys, extent checksums, and atomic rejection of corrupt/unsupported images; `make btrfs-test` now covers mount, chunk map, tree roots, paths, `ls`/`cat`/`stat`, data checksums, sparse files, and four rejection fixtures, and is a CI gate (G5b). Fixed `console_printf` length modifiers and zero padding, corrected `date` to the 100 Hz tick source, and added runtime US/AZERTY keyboard layouts (`keymap`) for PS/2 and USB HID with gate coverage. |
| 2026-11-28 | Added **Security Testing Matrix** section after P4 with planned test gates, Added **Crash Recovery Plan** after S4 documenting current state and G6 requirements, Added **CI Test Coverage Mapping** table showing which CI jobs cover which gates, Added **Change Advisory and Rollback Process** with rollback strategies for common scenarios, Updated **H2 VM matrix** to correctly reflect q35 profile exists (contradiction fixed), Updated **U0 Static user model** to mark implemented items (Invalid ELF, anonymous mmap), Expanded **T-track (Trust/Security)** with detailed implementation notes and dependencies, Added **Deferred Features Tracking** table for future work outside current scope, Fixed **Known gaps** section to distinguish completed vs pending items, Updated quick status indicators at top for easy reference |
| 2026-11-26 | Completed K2b phase 2: the xHCI driver switches a boot-protocol keyboard to boot mode, configures its interrupt-IN endpoint, and arms polled reports; `usbhid.c` translates the 8-byte boot report and injects characters into the shared keyboard ring. `make usb-test` starts with `-nodefaults`, injects `help` through the monitor, and requires `[usbhid]` markers and the shell's `Commands:` output. Also fixed initial kernel-task stack alignment after an aligned SSE spill in `serial_printf()` faulted. Report-protocol HID, BOT/SCSI, hubs, and hotplug remain. |
| 2026-11-25 | Completed K2b phase 0 & 1: The kernel scans PCI for an xHCI controller, `make usb-test` boots `q35` with `qemu-xhci`/`usb-kbd`/`usb-storage` and asserts the probe, the shell, and an untouched fixture, and CI runs that baseline. Removed the unused Rust xHCI stub; enumeration and class drivers remain. The xHCI driver resets and starts the controller, runs the command/event rings and command-completion waiters, resets root ports, and enumerates devices through device/configuration descriptors and `SET_CONFIGURATION`. `make usb-test` now requires both the `q35` USB keyboard and mass-storage device to enumerate, and CI keeps the gate. HID input, BOT/SCSI, hubs, and hotplug remain. |
| 2026-11-23 | Completed K2a: ATA PIO and bus-master DMA on `pc` plus a new AHCI driver on `q35`, a range-checked block-device layer, and a 64-entry write-back block cache; `make storage-test` verifies fixture reads/writes, transfers above the 256-sector command limit, and cache hit/invalidate/writeback/eviction behavior, while `make storage-absent-test` keeps the storage-absent boot path. Hardened PRD/PRDT limits, CAP.NP port decoding, DMA completion checks, AHCI link polling, and dirty-eviction error handling. |
| 2026-11-19 | Completed P4: IDT gates use explicit types and IST stacks, exception diagnostics report vector/error code/CR2 and resume trap-class faults, spurious IRQ7/IRQ15 are counted and logged, the keyboard path is verified end-to-end with injected scancodes, and the LAPIC timer runs on `q35` with the PIT retained on `pc`; `make interrupt-test` holds a 60 s stress window on both profiles. |
| 2026-11-18 | Completed P1, P2 & P3: contract version 3 carries the framebuffer, kernel-signature, and TCG2 event-log records; the UEFI loader fills the framebuffer from GOP; the kernel enforces a 24 MiB usable-memory minimum; BIOS fault injection plus `make uefi-map-test` cover malformed maps, reserved overlap, oversized images, and low memory. The kernel maps the handed-off framebuffer uncached and runs the console on it for both firmware paths; the BIOS loader selects a VBE linear mode; `UEFI_TEST_MAP_FAULT=3` mutates the firmware map and must recover through the `ExitBootServices` retry; `[fb] console ready` is a required smoke-test marker. ACPI tables are checksum- and bounds-validated with diagnostics, MADT overrides and TPM2/HPET are parsed, and LAPIC/I/O APIC plus timer capability are reported while IRQ delivery stays on the PIC; `make acpi-test` covers malformed fixtures and `make platform-test` verifies ACPI/PCI discovery on `pc` and `q35`. |
| 2026-11-17 | Completed P0: CI covers G0–G4, each test writes `build/log/versions.txt`, the Docker image is digest-pinned, and `toolchain.lock` guards drift. Fixed the UEFI build include path and objcopy conversion, reduced the 16 MiB kdump BSS buffer, and added a build-time check that the kernel stays below the loader image base. Restructured into tracks P/K/S/U/H/T/R. Recorded committed scope (writable Btrfs, USB classes, Secure Boot, measured boot, 2-3 machine matrix), critical path, release gates, decision log, and hardware-matrix handoff. |
| 2026-11-16 | Recorded firmware-backed allocator reservations, stack-bounded demand paging, address-space teardown, and Docker BIOS/user-mode test results for Milestone 5. |
| 2026-11-15 | Reconciled the starting point and milestone progress with current BIOS/UEFI QEMU tests, timer/scheduler behavior, user-mode integration coverage, the syscall argument-forwarding gap, and the unmounted Btrfs state. |
