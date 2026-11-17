# NovaT_OS – Agent Instructions

## Project Overview

Experimental 64-bit x86 operating system with a C monolithic kernel. The BIOS and
UEFI loaders reach the kernel shell in separate QEMU profiles. Physical hardware,
USB, Secure Boot/TPM, writable Btrfs, and standalone user programs are not verified.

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

# User-mode integration test (ring 3 hello, fork/CoW, mmap, pipe, signal)
make test

# User programs (separate Makefile; not packaged into the OS image)
make -C user_prog

# Fast minimal build (for iteration/debugging)
make MINIMAL=1 DEBUG=1

# Debug build with VMM prints
make DEBUG=1 VMM_DEBUG=1

# Rebuild everything
make rebuild

# Build with log output
make build-log
```

**Important**: User programs are built with a separate Makefile in `user_prog/`.
They are not built or packaged by the root `make`; building both does not produce a
verified runnable system.

## Run / Test

```bash
make run          # Launch the BIOS image in the configured QEMU profile
make run-serial   # Launch with serial output + debug log
make debug        # Launch paused for GDB (port 1234)
```

- `make run` delegates to `scripts/shell/run.sh` (checks the configured image exists and selects display mode based on the QEMU build)
- `make debug` delegates to `scripts/shell/qemu-debug.sh` (starts QEMU paused, GDB on tcp:1234)
- `make smoke-test` clean-builds the image and requires the serial `[shell] ready` marker within 60 seconds
- `make test` runs the embedded ring-3 integration profile; it does not launch standalone binaries from disk
- `make bootloader-test` checks stage-1 short reads, undersized disks, and invalid kernel signatures
- `make uefi-smoke-test` tests the FAT16 removable-media image with OVMF (default 128 MiB; `SMOKE_MEMORY` can be overridden)
- `.gdbinit` is pre-configured: `gdb build/kernel.elf` auto-connects, sets breakpoints at `scheduler_start` and `scheduler_bootstrap`
- Serial log: `build/log/serial.log`, QEMU debug log: `build/log/qemu_debug.log`

Planned gates that do not exist yet (do not cite them as passing): `make storage-test`,
`make storage-crash-test`, `make secureboot-test`, `make measured-boot-test`,
`make usb-test`.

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

**Known issues**: Page faults in user mode sometimes panic instead of being handled
gracefully; DMA needs testing; the Windows build script skips kernel compilation.
IRQ0 is unmasked when the scheduler starts, but `task_sleep_ms()` ignores its duration
and fairness is unverified. See `docs/STATUS_MATRIX.md` for the full matrix.

## Key Architecture Points

- **Kernel linked at 1 MiB** (`kernel/linker.ld`), user programs at `0x400000`
- **Boot contract**: version 2 in `kernel/boot/boot_contract.h`; it has no framebuffer,
  kernel-signature, or TCG2 event-log fields yet
- **Syscall ABI**: `RAX` carries the syscall number and return value; arguments use
  `RDI`, `RSI`, `RDX`, `R10`, `R8`, `R9`; the return path is `iretq`. All six
  arguments are exercised through anonymous `mmap`; file-backed `mmap` is unverified
- **Source layout**:
  - `kernel/arch/x86_64/` – GDT, IDT, PIC/APIC, TSS, syscall entry
  - `kernel/init/` – boot sequence and scheduler bootstrap
  - `kernel/mm/` – frame allocator, heap, VMM, paging, CoW
  - `kernel/task/` – tasks, scheduler, signals, sync, pipes
  - `kernel/fs/` – VFS, DevFS/MemFS, Btrfs
  - `kernel/drivers/` – ATA, block/cache, console, keyboard, timer, PCI, ACPI, NVMe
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
| `SMOKE_MEMORY` | 128M | Memory size for smoke tests |
| `UEFI_TEST_STALE_KEY=1` | 0 | Fault-inject the first stale `ExitBootServices` key |
| `OVMF` | `/usr/share/qemu/OVMF.fd` | OVMF firmware path |
| `CROSS_COMPILE` | (empty) | Toolchain prefix override |
| `EXTRA_MINIMAL_SOURCES` | (empty) | Add source files to minimal build |

## Known Limitations

- Btrfs is registered with VFS but not mounted; reads are unverified and tree
  operations are read-only. Writes use an in-memory Phase 1 CoW path that never
  reaches disk.
- IRQ0 drives scheduling in QEMU, but fairness, general kernel-task context
  switching, and timer-based sleep/wakeup are not established. `task_sleep_ms()`
  ignores its duration.
- No AHCI, xHCI/USB, or functional NVMe driver; the NVMe source is a PCI probe stub.
  ATA is initialized but disk I/O and DMA are not release-tested.
- Keyboard IRQ1 is unmasked at scheduler start, but keyboard input is not covered by
  a release test.
- No Secure Boot signing, TPM driver, or measured boot.
- No dynamic linking; standalone user programs are not packaged into the image and
  file-backed `mmap` is unverified.
- No verified OOM recovery; some user page faults still panic.
- Physical machines, `q35`, KVM, and `swtpm` profiles are untested.
- CI runs only the build and `make smoke-test`, not `make test`, `uefi-smoke-test`, or
  `bootloader-test`.

## Documentation

- `README.md` – Quick start and project overview
- `docs/ROADMAP.md` – Committed scope, tracks, release gates, and decision log
- `docs/STATUS_MATRIX.md` – Verified/unverified boundary
- `docs/ARCHITECTURE.md` – System architecture
- `docs/reference/BOOT_CONTRACT.md` – Boot handoff contract
- `docs/reference/USER_MODE_PROGRAMMING.md` – User mode and syscall ABI
- `docs/reference/DRIVER_DEVELOPMENT.md` – Driver guide
- `docs/reference/BTRFS_ONDISK_FORMAT.md` – Btrfs on-disk format
- `docs/reference/DEBUGGING.md` – Debugging notes
- `docs/reference/MUSL_PORTING.md` – musl porting notes
- `docs/reference/HARDWARE_MATRIX.md` – Physical-machine support matrix template
- `docs/LONG_TERM_VISION.md` – Non-binding vision; not a roadmap
- `docs/archived/` – Historical plans; do not treat them as current requirements
