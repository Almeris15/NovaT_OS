# NovaT_OS – Agent Instructions

## Project Overview

Experimental 64-bit x86 operating system with a C monolithic kernel. The BIOS and
UEFI loaders reach the kernel shell in separate QEMU profiles. Physical hardware,
physical USB controllers, Secure Boot/TPM on real firmware, physical-media Btrfs
durability (metadata mutation, file data writes, and the QEMU crash matrix are
verified on disposable images), and standalone user programs are not verified.

Read `docs/ROADMAP.md` before starting non-trivial work: it defines the committed
scope, non-goals, track IDs (`P`, `K`, `S`, `U`, `H`, `T`, `R`), release gates, and
acceptance criteria. `docs/STATUS_MATRIX.md` is the source of truth for what is
actually implemented, initialized, and tested.

Two separate build systems: the root `Makefile` builds the kernel images, and
`user_prog/Makefile` builds user-program binaries without packaging them into an
image.

## Toolchain

- **Compiler/binutils**: host `gcc`, `ld`, and `objcopy` by default; override with `CROSS_COMPILE` or individual variables.
- **Assembler**: `nasm` from `PATH` by default.
- **Emulator**: local `../qemu/build/qemu-system-x86_64` when present, otherwise `qemu-system-x86_64` from `PATH`.

## Build Commands

```bash
# Full kernel build (from repo root)
make clean && make

# Clean build and bounded BIOS/QEMU shell smoke test
make smoke-test

# Build and smoke-test the UEFI/OVMF removable-media image
make uefi-image
make uefi-smoke-test

# Boot fault-injected UEFI loaders and require the map rejection messages
make uefi-map-test

# Host-side ACPI fixture test (valid tables plus malformed rejection)
make acpi-test

# Boot the image on SeaBIOS pc and q35 and require ACPI/PCI discovery markers
make platform-test

# Interrupt/exception/timer/keyboard release test (PIT on pc, LAPIC on q35)
make interrupt-test

# Memory-hardening fault-injection gate (allocator, heap accounting/canary, NX/W^X, OOM, paging policy)
make memory-test

# Scheduler deadline, contention, sleep-order, priority, storage, and 60 s soak gate (pc and q35)
make scheduler-test

# Concurrent AHCI/cache/USB-MSC/e1000/USB-HID traffic gate with watchdog and unchanged fixtures
make concurrency-test

# Real-format Btrfs read path (mount, metadata/data checksums, rejection, parser fuzzing)
make btrfs-test

# Btrfs host-side read-only filesystem/checksum/extent/allocator walk
make btrfs-fsck BTRFS_FSCK_IMAGE=<image>

# Btrfs conservative host-side repair (one structurally valid metadata checksum)
make btrfs-repair BTRFS_FSCK_IMAGE=<image>

# Btrfs conservative repair gate (single-checksum repair and unchanged refusals)
make btrfs-repair-test

# Btrfs interoperability-boundary gate (fixture/layout plus optional btrfs-progs)
make btrfs-interop-test

# Btrfs journal crash/replay gate (commit point, replay, abort, torn header)
make btrfs-trans-test

# Btrfs metadata mutation gate (create/rename/unlink, split/merge, remount)
make btrfs-mutate-test

# Btrfs data-path gate (write/fsync, chunked crash replay, range writes, reboot)
make btrfs-data-test

# Btrfs latency/throughput benchmark gate (TCG baseline; KVM when /dev/kvm works)
make btrfs-bench-test

# S4 durability / G6 crash matrix (12 scenarios: interruptions, torn header, ENOSPC/OOM, multi-chunk, corruption)
make storage-crash-test

# T1 TPM 2.0 TIS/CRB, PCR read/extend, RNG, and no-device boot
make tpm-test

# G11 VM lifecycle: guest reboot/shutdown and optional-device absence
make vm-lifecycle-test

# VM-only persistent data volume, reboot/cold-boot persistence, and recovery
make vm-storage-test

# G13 guest clock: RTC wall clock, monotonic time, invalid-RTC fallback
make vm-time-test

# G14 e1000 networking, gateway reachability, and UDP host echo
make vm-network-test

# U1 dynamic linking, shared libraries, and shared-mapping gate
make u1-test

# U2 editor/copy and persistent userland smoke test
make vm-userland-test

# P6/G15 host-managed VM release/install/backup/restore gate
make vm-release-test

# USB xHCI bring-up, hub/HID enumeration, BOT/SCSI and hotplug
make usb-test

# User-mode integration test (fork/CoW, orphan reaping, fstat unlink, mmap teardown, pipe, signal)
make test

# Packaged /bin launch check (argv/env through shell `exec`)
make u0-test

# User programs (separate Makefile; the root build packages a curated subset under /bin)
make -C user_prog

# Fast minimal build (for iteration/debugging)
make MINIMAL=1 DEBUG=1

# Debug build with VMM prints
make DEBUG=1 VMM_DEBUG=1

# Rebuild everything
make rebuild

# Run every active release gate in one command (hours under TCG)
make check

# Run a subset of the gate matrix
make check CHECK_TARGETS="smoke-test test u0-test"

# Build with log output
make build-log

# Verify the toolchain matches toolchain.lock (used by CI)
make toolchain-lock-check

# Record the environment and toolchain used for a run (build/log/versions.txt)
make versions
```

**Important**: User programs are built with a separate Makefile in `user_prog/`.
The root `make` packages a curated static subset (`hello`, `u0test`,
`persist_init`, `timecheck`) into an embedded `/bin` archive
because the BIOS loader stages the kernel in the 512 KiB window below `0xA0000`;
the full `make -C user_prog` set is not packaged into the boot image. The normal
image measured 458,400 bytes after the F3 additions; check
`build/kernel.bin` size after adding static data or
packaged programs. Profiles that embed their own test ELF (`USERMODE_TEST`,
`MEMORY_TEST`, `SCHEDULER_TEST`, `STORAGE_TEST`, `STORAGE_ABSENT`,
`BTRFS_TEST`, `BTRFS_TRANS_TEST`, `BTRFS_MUTATE_TEST`, `BTRFS_DATA_TEST`,
`BTRFS_BENCH_TEST`, `STORAGE_CRASH_TEST`, `CONCURRENCY_TEST`, `USB_TEST`,
`TPM_TEST`, `NET_TEST`, `INTERRUPT_TEST`) package only `u0test` (or only their
required program) to stay under the limit; `VM_TIME_TEST` packages `timecheck`
and `VM_STORAGE_TEST` packages `persist_init`.

The Docker base image is pinned by digest and apt installs are pinned to a dated
`snapshot.ubuntu.com` archive (`ARG UBUNTU_SNAPSHOT`); one fixed-version
`ca-certificates` bootstrap comes from the base image's release pocket because
the minimal image has no CA bundle. `toolchain.lock` records
gcc, ld, objcopy, nasm, QEMU, Python, the apt snapshot stamp, and the OVMF hash;
regenerate it only inside the pinned container with `make toolchain-lock`, and
review the diff before committing. Changing the digest or `UBUNTU_SNAPSHOT`
changes package resolution and requires a lock update in the same change.

## Run / Test

```bash
make run          # Launch the BIOS image in the configured QEMU profile
make run-serial   # Launch with serial output + debug log
make debug        # Launch paused for GDB (port 1234)
```

- `make run` delegates to `scripts/shell/run.sh` (checks the configured image exists and selects display mode based on the QEMU build)
- `make debug` delegates to `scripts/shell/qemu-debug.sh` (starts QEMU paused, GDB on tcp:1234)
- `make smoke-test` clean-builds the image and requires the serial `[shell] ready` and `[fb] console ready` markers within 60 seconds
- `make test` runs the embedded ring-3 integration profile (hello, fork/CoW, VMA grow-down, split/merge partial `munmap`/`mprotect`, file-backed `MAP_PRIVATE`, partial `munmap`, and the `lseek`/`ioctl`/`fsync`/`dup`/`access`/`futex`/`madvise`/`setpgid`/DevFS validation markers) and then injects a zero-length `exec /mem/broken` (which must be rejected without killing the shell) plus `exec /bin/u0test alpha beta` through the shell, requiring deterministic `[U0] PASS` output from the packaged binary
- `make u0-test` clean-builds and runs only the packaged launch check: a rejected zero-length ELF, a bare-name `exec u0test alpha beta bare` that exercises `PATH` resolution, and archive registration plus argv/`PATH`/`USER` delivery
- `make bootloader-test` checks stage-1 short reads, undersized disks, invalid kernel signatures, injected malformed E820 maps, missing usable memory, oversized image claims, reserved regions overlapping the kernel, and the 16 MiB low-memory profile
- `make uefi-map-test` builds three fault-injected UEFI loaders: malformed-map and uncovered-kernel images must be rejected, and a map-mutation image must recover through the `ExitBootServices` retry to `[shell] ready`
- `make uefi-smoke-test` tests the FAT16 removable-media image with OVMF (default 128 MiB; `SMOKE_MEMORY` can be overridden)
- `make acpi-test` compiles the kernel ACPI parser for the host with synthetic RSDP/RSDT/XSDT/MADT/TPM2/HPET fixtures; malformed checksums, lengths, and MADT entries must be rejected with diagnostics, and a deterministic parser mutation fuzz loop requires every mutation to be accepted or rejected cleanly
- `make scheduler-test` builds with `SCHEDULER_TEST=1` and boots both `pc` (PIT) and `q35` (LAPIC timer) profiles: pre-scheduler picker/deadline/wakeup checks, then recursive-mutex and semaphore contention, tick-ordered sleep wakeups, priority selection under load, storage reads during a 60 s soak (`SCHEDULER_STRESS_SECONDS`, default 60) with monitor-injected keyboard `help`, and the stall watchdog diagnostic/arm/disarm
- `make concurrency-test` builds with `CONCURRENCY_TEST=1` and boots `q35` with AHCI, xHCI (hub/HID/USB-MSC), and e1000: separate kernel workers drive storage, block cache, USB-MSC, UDP echo, and ICMP while the shell polls USB HID input and the host injects `help` twice plus UDP echo traffic; requires every worker to finish, counters to advance without e1000 error-counter drift, the watchdog to pass, and both fixtures to stay byte-identical
- `make platform-test` boots the image on SeaBIOS `pc` and `q35`, requires LAPIC/I/O APIC reporting and the PIC-fallback marker, and asserts that PCI enumeration finds the host bridge, VGA, and an injected `pci-testdev` (1b36:0005)
- `make interrupt-test` builds with `INTERRUPT_TEST=1`, boots the `pc` (PIT) and `q35` (LAPIC timer) profiles, requires the breakpoint and spurious-IRQ self-tests plus injected PS/2 keyboard input to run `help`, switches to AZERTY and back through injected keys, and holds a 60 s timer-stress window with no fatal exception (override with `INTERRUPT_STRESS_SECONDS`)
- `make memory-test` builds with `MEMORY_TEST=1` and boots `pc` at 64 MiB and 32 MiB with SMEP exposed; it requires the kernel allocator self-test, heap accounting/fragmentation and canary detection (`DEBUG_BUILD`/`MEMORY_TEST`), deterministic heap `fail_after` injection at `task_create`, the task stack, a memfs write, the ELF image read, VFS open/read, pipe creation, and the exec load, the deterministically injected recoverable user page-table allocation failure with no frame leaks, the ring-3 fault-injection suite (SIGSEGV/SIGBUS, NX, W^X, duplicate release, mmap/stack/CoW OOM), post-OOM frame and page-table reclamation after each OOM kill, and injected `help` answered by the shell after the kills
- `make storage-test` builds with `STORAGE_TEST=1` and boots a two-disk fixture on `pc` (ATA PIO + bus-master DMA) and `q35` (AHCI), requiring fixture read/write, a >256-sector transfer, and cache hit/invalidate/writeback/eviction markers; the host then verifies the read-only fixture sectors are unchanged
- `make storage-absent-test` builds with `STORAGE_ABSENT=1` and requires `[shell] ready` with no block device registered
- `make btrfs-test` builds with `BTRFS_TEST=1`, boots `q35`/AHCI with one valid and four fault-injected real-format Btrfs fixtures, requires mount/chunk-map/root-tree/path/`readdir`/`cat`/nested/large-file/seek/sparse-hole/stat/data-checksum markers plus superblock, unsupported-feature, metadata, and data rejection diagnostics, runs a deterministic node/header/item mutation fuzz loop that must accept or reject each mutation cleanly, drives `mount`/`ls`/`stat`/`cat` through the shell, and verifies the fixtures are unchanged
- `make btrfs-fsck BTRFS_FSCK_IMAGE=<image>` runs the host-side read-only filesystem/checksum/extent-tree and `NVTALLOC` allocator walk (the same verifier reused by the mutation, data, and crash gates); it reports disagreement without modifying the image
- `make btrfs-repair BTRFS_FSCK_IMAGE=<image>` / `make btrfs-repair-test` exercises conservative host-side repair: one structurally valid metadata block with a bad checksum is recomputed in a temporary copy only after the complete repaired copy passes data/tree/extent/allocator verification, then atomically replaces the image; bad superblocks, bad data, structural tree failures, and multiple damaged metadata blocks are refused with the image byte-unchanged, and clean images stay unchanged
- `make btrfs-interop-test` checks the documented interoperability boundary with deterministic fixture/layout assertions, NovaT rejection of fault variants, and, when `btrfs-progs` is available (`PATH` or `BTRFS_PROGS_DIR`), external `dump-super` recognition plus clean refusal of `btrfs check --readonly`/`dump-tree` on a NovaT fixture and NovaT refusal of a standard `mkfs.btrfs --mixed` image; the external branch records SKIP when absent and `BTRFS_INTEROP_REQUIRE_TOOLS=1` makes that fatal. General Btrfs write interoperability is not claimed
- `make btrfs-trans-test` builds with `BTRFS_TRANS_TEST=1` and boots a disposable journal fixture three times: the first stops after the synced journal commit point and is killed, the second must replay the committed entries before mounting and then prove commit/abort, and the third tears the newest header and must fall back to the previous commit
- `make btrfs-mutate-test` builds with `BTRFS_MUTATE_TEST=1` and boots a disposable writable fixture (`NOVATBTRFSMUT`, carrying the `NVTALLOC` allocator state block) three times: create/rename/unlink and a forced leaf split, a cold boot plus unlink to force a merge/repack, and a final cold boot; the kernel applies changes with path-copy B-tree updates (`btrfs_pathcopy.c`/`btrfs_commit.c`) and the host independently walks the on-disk trees to re-check the `DIR_ITEM` entries and the extent tree, validates the allocator state, and requires the superblock generation to advance
- `make btrfs-data-test` builds with `BTRFS_DATA_TEST=1` and boots a disposable writable fixture (`NOVATBTRFSDATA`) four times: write and `fsync` pattern A then stop at the journal commit point (the host kills QEMU and verifies the on-disk tree still holds A with the journal committed), replay B plus append C and truncate to 10240 bytes then remount and verify, write a 1 MiB file (offset overwrite, truncate, append), an 8 MiB file (truncate, unlink), and a persistent 12 MiB file and stage the last chunk of a three-chunk file at the commit point, replay that chunk and verify, and a final cold boot; the host independently resolves each file, reconstructs its extents, verifies every data checksum and the extent tree, compares the bytes, and checks the allocator generation advanced
- `make btrfs-bench-test` builds with `BTRFS_BENCH_TEST=1` and runs a post-scheduler kernel task against a disposable writable fixture on the 100 Hz timer: metadata create/unlink, 4 KiB commit writes, 1 MiB sequential write, 1 MiB warm and cold reads, and populated-file unlink. It writes parsed metrics to `build/btrfs-bench-test/log/metrics.txt` and verifies the fixture afterward. The KVM profile runs only if a QEMU KVM probe succeeds; otherwise it records a documented skip (the development host skipped KVM because `/dev/kvm` is not readable/writable; `BTRFS_BENCH_REQUIRE_KVM=1` makes that fatal)
- `make storage-crash-test` builds with `STORAGE_CRASH_TEST=1` and drives twelve scenarios over disposable writable fixtures: create/read/update/reboot persistence; a transaction interrupted before the journal COMMITTED header (previous data survives, no replay); one interrupted after it (next mount replays); a torn newest header (fallback to the previous applied commit); safe rejection of a corrupt superblock, data block, or metadata tree block with diagnostics; unlink/create under ENOSPC and truncate under OOM; and a three-chunk write interrupted after chunk 1, 2, or 3 with replay. The kernel selects the scenario and boot phase from a control block in the fixture's reserved pre-journal area (0x1F000); the host kills QEMU at each interruption and independently verifies data, journal state, extent tree, allocator generation, and the read-only `make btrfs-fsck` walk between boots
- `make usb-test` builds with `USB_TEST=1` and boots `q35` with `qemu-xhci`, `usb-kbd`, and `usb-storage` under `-nodefaults`, so the USB keyboard is the only input source; it verifies the K2b phase-2 xHCI bring-up, root-port enumeration/configuration of both devices, a boot-protocol HID keyboard with an armed interrupt-IN endpoint, injected `help` producing `[usbhid]` markers and the shell's `Commands:` output, an AZERTY switch round trip through the HID path, a clean boot, and an untouched fixture
- `make vm-storage-test` builds with `VM_STORAGE=1 VM_STORAGE_TEST=1` and boots `q35` with a second raw IDE disk mounted at `/persist`; it installs `/persist/init` from `/bin/persist_init` on first boot, requires the ring-3 init marker after guest reboot, cold boot, and a copied backup image, verifies a guest marker write and the host-side Btrfs content, and requires missing, corrupt-superblock, and unsupported-allocator-version volumes to fall back to the shell without modification
- `make vm-time-test` builds with `VM_TIME_TEST=1` and boots `pc` and `q35`: a post-scheduler kernel task must show monotonic advance and a valid, advancing UTC wall clock anchored from the CMOS RTC, the harness injects `date` and `exec /bin/timecheck`, and a second image built with `VM_TIME_TEST_RTC_FAULT=1` must report the unavailable RTC, keep monotonic time, skip the wall-clock checks, and reach the shell
- `make vm-network-test` builds with `NET_TEST=1`, boots `pc` and `q35` with e1000/user networking, checks static IPv4/IPv6 configuration, IPv4 UDP loopback, gateway ARP and ICMP, host-forwarded UDP echo to guest port 7, and shell `ifconfig`; network absence must remain non-fatal. IPv6 gateway connectivity is not yet gated.
- `make u1-test` checks a self-contained ET_DYN, a `PT_INTERP=/bin/ld.so` program with `DT_NEEDED`, `dlopen`/`dlsym`/`dlclose` (including a dependent shared object), preservation of live linker handles after rejected `exec`, file-backed `MAP_SHARED` aliases and writeback, and `fork` + `MAP_SHARED` reference accounting (shared alias stays shared, exit/reap drops the reference, last reference flushes). `wait(NULL)` is supported. The supported RELA set is `R_X86_64_RELATIVE`, `R_X86_64_64`, `R_X86_64_GLOB_DAT`, and `R_X86_64_JUMP_SLOT`; SysV `DT_HASH` is required. REL, TLS, `TEXTREL`, and unsupported relocations are not supported. Static remains the default/release model.
- `make vm-userland-test` builds U2 writable and read-only profiles packaging `/bin/editor`, `/bin/fileutil`, `/bin/persist_init`, `/bin/fault`, and `/bin/svcdemo`; it verifies userland metadata listing, shell history and command/path completion, cp/du/find/grep, scripts, multi-stage pipelines (up to four stages, three-stage 128 KiB pipeline), growable output redirection up to 1 MiB, chmod metadata, shell file listing/move/remove, editor search/undo/numbered lines/create/open/edit/save and an 8 MiB 8192-line open/resave round trip with exact host bytes, copy and cold-boot persistence, injected `/dev/fail-read` and `/dev/fail-write` device I/O failures, shell recovery after a faulting user image, the `/persist/services.conf` service manager (`service list/start/stop/restart/log`, per-service `/persist/log/<name>.log` capture), safe editor-save rejection with an exhausted allocator or read-only mount while preserving exact file bytes, and recovery-shell behavior with missing/rejected disks. Arbitrary static programs are packaged with `PACKAGED_USER_PROGS_EXTRA`; general on-guest package installation remains uncovered.
- `make vm-release-test` creates a versioned SHA-256 release bundle and a 128 MiB NovaT data disk, then tests bundle rejection, host install/upgrade/rollback and complete stopped-VM backup/restore with q35/OVMF/TCG. It does not authenticate publishers and does not verify physical media or power-loss behavior.
- `make smoke-test`, `make test`, `make u0-test`, `make uefi-smoke-test`, `make uefi-map-test`, `make bootloader-test`, `make acpi-test`, `make platform-test`, `make interrupt-test`, `make memory-test`, `make scheduler-test`, `make concurrency-test`, `make storage-test`, `make storage-absent-test`, `make btrfs-test`, `make btrfs-trans-test`, `make btrfs-mutate-test`, `make btrfs-data-test`, `make btrfs-repair-test`, `make btrfs-interop-test`, `make btrfs-bench-test`, `make storage-crash-test`, `make usb-test`, `make vm-lifecycle-test`, `make vm-storage-test`, `make vm-time-test`, `make vm-network-test`, `make u1-test`, `make vm-userland-test`, `make vm-release-test`, `make measured-boot-test`, and `make secureboot-test` write test provenance with the git commit/dirty state and QEMU, OVMF, and toolchain versions
- CI runs the build, `make toolchain-lock-check`, `make test`, `make u0-test`, `make uefi-smoke-test`, `make uefi-map-test`, `make bootloader-test`, `make acpi-test`, `make platform-test`, `make interrupt-test`, `make memory-test`, `make scheduler-test`, `make concurrency-test`, `make storage-test`, `make storage-absent-test`, `make btrfs-test`, `make btrfs-trans-test`, `make btrfs-mutate-test`, `make btrfs-data-test`, `make btrfs-repair-test`, `make btrfs-interop-test`, `make btrfs-bench-test`, `make storage-crash-test`, `make usb-test`, `make vm-lifecycle-test`, `make vm-storage-test`, `make vm-time-test`, `make vm-network-test`, `make u1-test`, `make vm-userland-test`, `make vm-release-test`, `make measured-boot-test`, and `make secureboot-test`; each job uploads its logs and provenance. `make check` runs the same matrix locally. The host `make btrfs-fsck` verifier is reused by the mutation/data/crash gates rather than run as a separate CI job; the interop gate runs its optional external branch only when `btrfs-progs` is present and records a skip otherwise; the benchmark records a KVM skip when `/dev/kvm` is unavailable. A separate weekly workflow rebuilds the image without cache and re-runs `make toolchain-lock-check`.
- `.gdbinit` is pre-configured: `gdb build/kernel.elf` auto-connects, sets breakpoints at `scheduler_start` and `scheduler_bootstrap`
- Serial log: `build/log/serial.log`, QEMU debug log: `build/log/qemu_debug.log`

`make measured-boot-test` exists and is listed in CI. Do not cite it as passing
without run evidence for the relevant commit.

`make btrfs-fsck BTRFS_FSCK_IMAGE=<image>` is a host-side read-only diagnostic;
it writes nothing. Repair is a separate explicit mode (`make btrfs-repair`, or
`btrfs-fsck.sh --repair`) limited to one structurally valid metadata checksum
with full-copy verification; unrepairable images are left byte-unchanged.
`make scheduler-test` defaults to a
60 s soak (`SCHEDULER_STRESS_SECONDS`, 1-180) on both `pc` and `q35`, and
`make concurrency-test` boots `q35` with AHCI, xHCI/HID/USB-MSC, and e1000
fixtures under a watchdog.

`make usb-test` verifies controller bring-up, hub topology, root-port
enumeration/configuration, boot- and report-protocol HID input, BOT/SCSI mass
storage I/O, storage and keyboard hotplug, and an untouched fixture on `q35`;
it does not yet cover physical controllers or non-`q35` host controllers.

## Debugging

```bash
# Automated GDB probe (20s timeout, logs to build/log/gdb_probe.log)
bash scripts/shell/gdb-probe.sh

# Bisect crash-causing modules
bash scripts/shell/module_bisect.sh

# GDB manual attach: start `make debug`, then in another terminal:
gdb build/kernel.elf
target remote :1234
```

**Known issues**: `make MINIMAL=1` builds a reduced kernel and boots it to the
front page, then halts; that profile omits USB, networking, Btrfs/devfs
bring-up, and the fault-injection self-tests, so it provides no interactive
shell. Use the normal build for the shell. DMA needs testing; there is no
native Windows build path (use Docker or WSL).
IRQ0 is unmasked when the scheduler starts. Scheduler deadlines, contention,
timer-preemptive fairness, priority under load, the storage/network/USB
concurrency gate, and the watchdog are verified by `make scheduler-test` and
`make concurrency-test`; physical scheduling and hardware timer behavior remain
unverified. See `docs/STATUS_MATRIX.md` for the full matrix.

## Key Architecture Points

- **Kernel linked at 1 MiB** (`kernel/linker.ld`), user programs at `0x400000`; `__kernel_end` (including BSS) must stay below `0x400000` or ELF loading rejects user segments. Large per-transaction Btrfs scratch buffers are heap-allocated, not static.
- **Boot contract**: version 3 in `kernel/boot/boot_contract.h`; 152 bytes carrying the
  memory map, image bounds, a framebuffer record (VBE on BIOS, GOP on UEFI), a
  validated-but-unused kernel signature record, and a TCG2 event-log placeholder. The
  kernel requires at least 24 MiB of usable RAM and rejects 16 MiB profiles
- **Framebuffer console**: the kernel maps the handed-off range uncached, verifies it
  with a write/read self-test, and logs `[fb] console ready`; the VGA text console is
  the legacy fallback when the record is missing or the mapping fails
- **Syscall ABI**: `RAX` carries the syscall number and return value; arguments use
  `RDI`, `RSI`, `RDX`, `R10`, `R8`, `R9`; the return path is `iretq`. All six
  arguments are exercised through anonymous `mmap`; file-backed `MAP_SHARED` and
  `MAP_PRIVATE` are covered by `make u1-test` and `make test`
- **Source layout**:
  - `kernel/arch/x86_64/` – GDT, IDT, PIC/APIC, TSS, syscall entry
  - `kernel/init/` – boot sequence and scheduler bootstrap
  - `kernel/mm/` – frame allocator, heap, VMM, paging, VMA table, CoW
  - `kernel/task/` – tasks, scheduler, signals, sync, pipes, watchdog, concurrency self-test
  - `kernel/fs/` – VFS, DevFS/MemFS, Btrfs
  - `kernel/drivers/` – ATA, block/cache, console, keyboard/keymap, timer, PCI, ACPI, NVMe, xHCI, USB HID
  - `kernel/include/task/io_lock.h` – single recursive I/O and network lock interfaces
  - `kernel/ipc/` – capability, endpoint, message, portal sources (not all compiled)
  - `kernel/exec/` – ELF loader and user-mode transition
  - `kernel/shell/` – kernel shell
- **User libc**: `user_prog/libc/libc.c` (separate from the kernel's `kernel/lib/libc.c`)
- **VMM_DEBUG=1** enables debug prints in the virtual memory manager

## Makefile Variables

| Variable | Default | Purpose |
| ---------- | --------- | --------- |
| `MINIMAL=1` | 0 | Build minimal kernel (faster iteration) |
| `DEBUG=1` | 0 | Use `-Og -g` instead of `-O2` |
| `VMM_DEBUG=1` | 0 | Enable VMM debug prints |
| `USERMODE_TEST=1` | 0 | Run the embedded user-mode integration profile |
| `INTERRUPT_TEST=1` | 0 | Add boot-time exception/spurious-IRQ self-tests |
| `INTERRUPT_STRESS_SECONDS` | 60 | Timer-stress window for `make interrupt-test` |
| `SCHEDULER_TEST=1` | 0 | Enable the scheduler self-test/stress profile for `make scheduler-test` |
| `SCHEDULER_STRESS_SECONDS` | 60 | Soak window for `make scheduler-test` (integer 1-180) |
| `CONCURRENCY_TEST=1` | 0 | Enable the concurrent storage/cache/USB/network keyboard profile for `make concurrency-test` |
| `BTRFS_FSCK_IMAGE` | (empty) | Existing image path for `make btrfs-fsck` or `make btrfs-repair` |
| `BTRFS_PROGS_DIR` | (empty) | Extracted `btrfs-progs` directory for `make btrfs-interop-test` |
| `BTRFS_INTEROP_REQUIRE_TOOLS` | 0 | Make a missing `btrfs-progs` a failure instead of a skip in `make btrfs-interop-test` |
| `USB_TEST=1` | 0 | Add USB self-test markers and HID keyboard checks for `make usb-test` |
| `BTRFS_TEST=1` | 0 | Add the S0 read-path self-test for `make btrfs-test` |
| `BTRFS_TRANS_TEST=1` | 0 | Add the S1 journal crash/replay self-test for `make btrfs-trans-test` |
| `BTRFS_MUTATE_TEST=1` | 0 | Add the S2/A2b metadata-mutation self-test for `make btrfs-mutate-test` |
| `BTRFS_DATA_TEST=1` | 0 | Add the S3 data-path self-test for `make btrfs-data-test` |
| `BTRFS_BENCH_TEST=1` | 0 | Add the F3 benchmark task for `make btrfs-bench-test` |
| `BTRFS_BENCH_REQUIRE_KVM` | 0 | Make an unavailable KVM benchmark profile fatal instead of a skip |
| `STORAGE_CRASH_TEST=1` | 0 | Add the S4 durability/crash-matrix self-test for `make storage-crash-test` |
| `VM_STORAGE=1` | 0 | Mount the optional second raw disk at `/persist` and launch `/persist/init` |
| `VM_STORAGE_TEST=1` | 0 | Add the S5/G12 persistence self-test markers for `make vm-storage-test` |
| `VM_STORAGE_READONLY=1` | 0 | Mount `/persist` read-only for the G16 read-only-storage test profile |
| `VM_TIME_TEST=1` | 0 | Add the P5/G13 clock self-test task for `make vm-time-test` |
| `NET_TEST=1` | 0 | Add the G14 networking self-test task for `make vm-network-test` |
| `U1_TEST=1` | 0 | Package the U1 ET_DYN relocation smoke program for `make u1-test` |
| `U2_TEST=1` | 0 | Package editor and file utilities for `make vm-userland-test` |
| `VM_TIME_TEST_RTC_FAULT=1` | 0 | Simulate an unavailable RTC in the G13 invalid-clock image |
| `TPM_TEST=1` | 0 | Add TIS/CRB PCR and GetRandom self-tests for `make tpm-test` |
| `SMOKE_MEMORY` | 128M | Memory size for smoke tests |
| `UEFI_TEST_STALE_KEY=1` | 0 | Fault-inject the first stale `ExitBootServices` key |
| `UEFI_TEST_MAP_FAULT` | 0 | Build knob for `make uefi-map-test` loader faults (1 malformed descriptor, 2 uncovered kernel, 3 map mutation before `ExitBootServices`) |
| `OVMF` | `/usr/share/qemu/OVMF.fd` | OVMF firmware path |
| `UEFI_IMAGE_BASE` | 0x1000000 | PE load address of the UEFI loader; must stay above `__kernel_end` |
| `CROSS_COMPILE` | (empty) | Toolchain prefix override |
| `EXTRA_MINIMAL_SOURCES` | (empty) | Add source files to minimal build |

## Known Limitations

- Btrfs is registered with VFS but not mounted as root; `make btrfs-test` mounts a
  real-format fixture read-only at `/disk` and verifies metadata and data
  checksums. S1 adds a block-level redo journal (`make btrfs-trans-test`) covering
  commit, crash replay, abort, and torn-header recovery. S2/A2b adds metadata
  mutation (`make btrfs-mutate-test`): `btrfs_mutate.c` performs high-level
  namespace operations and direct lookups while `btrfs_pathcopy.c`/`btrfs_commit.c`
  apply bounded item changes with path-copy B-tree updates, CoW-allocate and
  journal only changed paths, plan the mutually referential root/extent trees with
  reversible allocator checkpoints, and commit through the S1 journal, so entries
  survive remount and cold boot on a disposable image carrying the NovaT
  `NVTALLOC` allocator block. There is no whole-tree item budget; transactions
  are bounded by `BTRFS_PC_MAX_CHANGES`/`BTRFS_PC_MAX_BLOCKS` (1024 each). S3 adds
  file data writes (`make btrfs-data-test`): `btrfs_data.c` writes bounded ranges
  in 64 KiB commits, allocates contiguous runs, hashes each 4 KiB block with
  BLAKE2b-256, adds batched `EXTENT_CSUM` items, and commits the data, checksum,
  filesystem, extent, and root trees through the journal; extents are capped at
  128 KiB with at most 256 per inode, and files are capped at 16 MiB (the gate
  verifies a persistent 12 MiB file). A3 maintains extent-tree and per-chunk
  block-group accounting incrementally in each path-copy commit:
  `EXTENT_ITEM`s with inline `EXTENT_DATA_REF`s for file extents,
  `METADATA_ITEM`s with `TREE_BLOCK_REF`s for live tree blocks (including the
  static chunk-tree block in the SYSTEM chunk), and per-chunk
  `BLOCK_GROUP_ITEM`s for the SYSTEM and mixed chunks whose `used` is the sum of
  the tracked extents inside that chunk; a host-side walk in the mutation, data,
  and crash gates verifies records, refs, block-group values, and
  free-range/cursor agreement. The extent tree has one ref per extent (snapshots,
  clones, shared-ref semantics, and compression are deferred/unsupported), and the
  journal is not a Btrfs log tree, so images mutated through it are not expected
  to mount in another Btrfs implementation. S4 (`make storage-crash-test`) adds a
  twelve-scenario crash matrix: create/read/update/reboot persistence,
  interruption before and after the journal COMMITTED header, torn-header
  fallback, safe rejection of corrupt superblock/data/metadata tree blocks,
  unlink and create under ENOSPC, truncate under OOM, and a three-chunk write
  interrupted after chunk 1, 2, or 3 with replay and verification. It runs under
  QEMU/TCG with host-side process kills; physical power loss remains H0/H1 work.
  The read-only `make btrfs-fsck BTRFS_FSCK_IMAGE=<image>` walk reports
  filesystem, checksum, extent-tree, and allocator disagreement without modifying
  the image. `make btrfs-repair`/`make btrfs-repair-test` add conservative
  host-side repair of one structurally valid metadata checksum after full-copy
  verification and refuse bad superblocks, bad data, structural failures, and
  multiple damaged metadata blocks unchanged. `make btrfs-interop-test` checks the
  documented boundary (including optional external `btrfs-progs` behavior) without
  claiming general Btrfs write interoperability; `make btrfs-bench-test` records
  TCG latency/throughput metrics and skips KVM with the recorded reason when
  `/dev/kvm` is unusable (KVM remains unverified on the development host, and no
  tuning change was made from TCG-only data). Btrfs and ACPI parsers run
  deterministic mutation fuzz loops in `make btrfs-test`/`make acpi-test` alongside
  their malformed fixtures. S5/G12 (`make vm-storage-test`) adds a VM-only
  persistent data volume: a second raw IDE disk is mounted at `/persist`,
  `/persist/init` is installed and launched in ring 3, and data survives guest
  reboot, cold boot, and a host-side image copy. It rejects missing, corrupt, and
  allocator-version-mismatched volumes without modifying them. It is not a
  persistent system root; the raw unpartitioned disk layout is intentional and
  GPT/partition discovery, mount options, and trim/discard are explicit F3
  non-goals. Its `NVTALLOC`/journal extensions are not generally interoperable
  Btrfs. The kernel-hosted F2 service manager reads `/persist/services.conf`
  (`name /path [args...]`, up to four services), captures service stdout/stderr
  to `/persist/log/<name>.log`, exposes shell `service list/start/stop/restart/log`,
  and stops services on reboot/shutdown; it is inactive when `/persist` is
  absent, rejected, or read-only. There is no userland PID 1 or restart policy.
  See `docs/reference/VM_STORAGE.md`. The U2 editor has an 8 MiB save/open limit
  with a growable mmap-backed user heap and staged saves; shell pipelines support
  up to four stages and capture up to 1 MiB. P5/G13 (`make vm-time-test`) anchors
  the UTC wall clock once from the CMOS RTC and advances it with the 100 Hz tick;
  monotonic time always works, and `CLOCK_REALTIME` fails when no valid RTC is
  available. There is no NTP, timezone, paravirtual clock, RTC write, or
  physical-machine validation. See `docs/reference/TIME.md`.
- IRQ0 (PIT on `pc`) and the LAPIC timer (`q35`) drive scheduling at 100 Hz in QEMU,
  with deadline sleep, timer-preemptive fairness, priority under load, recursive
  mutex/semaphore contention, sleep/wake ordering, and a 60-second soak with
  keyboard input and storage reads covered by `make scheduler-test`; block, cache,
  ATA, AHCI, xHCI, USB-MSC, network, and keyboard concurrency is exercised by
  `make concurrency-test` with the progress watchdog armed. Physical-machine
  timing remains unverified.
- AHCI is verified on the `q35` QEMU profile and ATA PIO/bus-master DMA on `pc`
  (`make storage-test`); physical disks, ATA/AHCI hotplug, and DMA above 4 GiB are
  untested. xHCI enumerates root-port devices, a hub with its child keyboard, and a
  USB mass-storage device; `make usb-test` verifies report-protocol HID input,
  BOT/SCSI fixture I/O, and storage/keyboard hotplug on `q35`. Physical controllers
  and non-`q35` host controllers are untested. The NVMe source is a PCI probe stub.
- G14 networking (`make vm-network-test`) verifies the QEMU e1000 only, using
  polled Ethernet/ARP/IPv4/ICMP/UDP and static IPv4/IPv6 configuration. IPv6
  NDP/ICMPv6/UDP and `ping6` exist, but IPv6 connectivity is not yet gated.
  There is no DHCP/DHCPv6, DNS, TCP, socket ABI, or physical NIC validation.
- Keyboard IRQ1 is unmasked at scheduler start and `make interrupt-test` verifies
  QEMU-injected PS/2 scancodes end-to-end; `make usb-test` verifies QEMU-injected
  USB HID report-protocol keys. Both gates also switch to AZERTY with `keymap fr`
  and back to US through injected keys. Only US QWERTY and French AZERTY are
  implemented; physical keyboards are untested.
- Secure Boot signing and OVMF enrollment are verified by `make secureboot-test`;
  TPM 2.0 PCR/RNG and UEFI measured boot are gated by `make tpm-test` and
  `make measured-boot-test`; physical firmware and TPM validation remain
  unverified. The T3 model is an offline, single-user, trusted-console VM with
  no user identity, permission enforcement, secret storage, or protection from
  the host (`docs/reference/SECURITY_MODEL.md`).
- Dynamic linking is a minimal checked ELF subset, not general glibc compatibility;
  standalone user programs are not generally packaged into the release image.
  File-backed `MAP_SHARED` is tested by `make u1-test`; file-backed `MAP_PRIVATE`
  private-copy semantics, grow-down mappings, and partial `munmap`/`mprotect`
  split/merge are tested by `make test` using a fixed 32-region per-task VMA table
  (no heap allocation; table limit is a documented constraint).
- OOM recovery is verified by `make memory-test` at 64 MiB and 32 MiB: a
  victim's stack/CoW fault returns SIGBUS, its frames and page tables are
  reclaimed, and the shell still answers `help`. Kernel-heap failure is injected
  at `task_create`, the task stack, a memfs write, the ELF image read, VFS
  open/read, pipe creation, and exec loading, and heap accounting/fragmentation
  and the debug-build canary are checked. User-facing page-table construction
  allocation failures free newly allocated page-table frames and return an error
  (propagated as `SIGBUS` on a user fault); structural page-table corruption
  still panics by design. There is no OOM killer, per-task reserve, or swapping;
  user page faults terminate the faulting task (a shell-launched program returns
  to the shell; a forked child is reaped with status 128 + signal), while kernel
  page faults panic.
- Physical machines and KVM profiles are untested; `swtpm` is exercised by `make tpm-test` inside the pinned CI container.
- CI runs the active gate matrix under TCG only; `/dev/kvm`, physical
  machines, and host-only VirtualBox profiles are not exercised in CI. The host
  `make btrfs-fsck` walk is reused inside the Btrfs gates rather than a separate
  job; the interop external branch is skipped when `btrfs-progs` is absent, and
  the benchmark records its KVM skip reason.
- The UEFI loader reserves the kernel image plus BSS at 1 MiB and is linked at
  `UEFI_IMAGE_BASE` (16 MiB). `__kernel_end` must stay below that base or the UEFI
  build fails; keep large static buffers out of the kernel.

## Documentation

- `README.md` – Quick start and project overview
- `RELEASE.md` – Release profile, artifact layout, install/upgrade/rollback/backup, and evidence requirements
- `docs/ROADMAP.md` – Committed scope, tracks, release gates, refinement plan, and decision log
- `docs/STATUS_MATRIX.md` – Verified/unverified boundary
- `docs/ARCHITECTURE.md` – System architecture
- `docs/reference/BOOT_CONTRACT.md` – Boot handoff contract
- `docs/reference/USER_MODE_PROGRAMMING.md` – User mode and syscall ABI
- `docs/reference/DRIVER_DEVELOPMENT.md` – Driver guide
- `docs/reference/BTRFS_ONDISK_FORMAT.md` – Btrfs on-disk format
- `docs/reference/VM_STORAGE.md` – S5/G12 persistent data volume, init path, version gate, and backup/rollback model
- `docs/reference/TIME.md` – P5/G13 guest clock, RTC anchoring, syscall/shell interface, and time gate
- `docs/reference/NETWORK.md` – G14 e1000 networking scope, configuration, interfaces, and test gate
- `docs/reference/SECURITY_MODEL.md` – T3 VM security model, trust boundaries, out-of-scope controls, and proposed gates
- `docs/reference/DEBUGGING.md` – Debugging notes
- `docs/reference/MUSL_PORTING.md` – musl porting notes
- `docs/reference/HARDWARE_MATRIX.md` – Physical-machine support matrix template
- `docs/LONG_TERM_VISION.md` – Non-binding vision; not a roadmap
- `docs/archived/` – Historical plans; do not treat them as current requirements
