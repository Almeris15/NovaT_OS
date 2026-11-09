# NovaT_OS – Agent Instructions

## Project Overview

Experimental 64-bit x86 OS. BIOS and UEFI loaders reach the shell in separate QEMU profiles; physical hardware, user-mode, and Btrfs are not verified end-to-end. Two separate build systems: root `Makefile` builds the kernel images, and `user_prog/Makefile` builds user-program binaries without packaging them into an image.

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

**Important**: User programs are built with a separate Makefile in `user_prog/`. They are not built or packaged by the root `make`; building both does not yet produce a verified runnable system.

## Run / Test

```bash
make run          # Launch the BIOS image in the configured QEMU profile
make run-serial   # Launch with serial output + debug log
make debug        # Launch paused for GDB (port 1234)
```

- `make run` delegates to `scripts/shell/run.sh` (checks the configured image exists and selects display mode based on the QEMU build)
- `make debug` delegates to `scripts/shell/qemu-debug.sh` (starts QEMU paused, GDB on tcp:1234)
- `make smoke-test` clean-builds the image and requires the serial `[shell] ready` marker within 60 seconds
- `make bootloader-test` checks stage-1 short reads, undersized disks, and invalid kernel signatures
- `make uefi-smoke-test` tests the FAT16 removable-media image with OVMF (default 128 MiB; `SMOKE_MEMORY` can be overridden)
- `.gdbinit` is pre-configured: `gdb build/kernel.elf` auto-connects, sets breakpoints at `scheduler_start` and `scheduler_bootstrap`
- Serial log: `build/log/serial.log`, QEMU debug log: `build/log/qemu_debug.log`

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

**Known issues**: Page faults in user mode sometimes panic instead of handling gracefully; DMA needs testing; Windows build script skips kernel compilation. Timer IRQ (IRQ0/PIT) is masked during boot — preemptive multitasking is not active. See docs/STATUS_MATRIX.md for the full status matrix.

## Key Architecture Points

- **Kernel linked at 1 MiB** (`kernel/linker.ld`), user programs at `0x400000`
- **User program ABI**: intended x86-64 System V convention; experimental and not verified end-to-end
- **User libc**: `user_prog/libc/libc.c` (separate from kernel's `kernel/libc.c`)
- **Kernel C files**: `kernel/*.c`, drivers in `kernel/drivers/`, filesystem in `kernel/fs/`
- **Assembly**: `kernel/*.asm` (kernel_entry, gdt, idt, syscall) — compiled with NASM `elf64`
- **VMM_DEBUG=1** enables debug prints in the virtual memory manager

## Makefile Variables

| Variable | Default | Purpose |
| ---------- | --------- | --------- |
| `MINIMAL=1` | 0 | Build minimal kernel (faster iteration) |
| `DEBUG=1` | 0 | Use `-Og -g` instead of `-O2` |
| `VMM_DEBUG=1` | 0 | Enable VMM debug prints |
| `EXTRA_MINIMAL_SOURCES` | (empty) | Add source files to minimal build |

## Known Limitations

- Btrfs is read-only for root; writes go to `/mem` (memfs overlay) via Phase 1 in-memory CoW
- Timer IRQ masked during boot (preemptive multitasking not active)
- Scheduler runs cooperatively (timer preemption disabled)
- Btrfs parsing and `/mem` code are not integrated as a verified mounted filesystem in normal boot
- No dynamic linking for user programs (static only)
- DMA implemented but needs testing
- Page faults in user mode sometimes panic instead of handling gracefully

## Documentation

- `README.md` – Quick start and project overview
- `docs/QUICK_START.md` – Build, run, shell commands, test sequence
- `docs/PROJECT_STATUS.md` – Full status, roadmap, architecture
- `docs/ARCHITECTURE.md` – System architecture diagrams
- `docs/USER_MODE_GUIDE.md` – User mode and demand paging details
- `docs/BTRFS_IMPLEMENTATION.md` – Btrfs architecture
- `docs/BTRFS_ONDISK_FORMAT.md` – Btrfs on-disk format
- `docs/DRIVER_DEVELOPMENT.md` – Driver development guide
- `docs/IMPROVEMENT_PLAN.md` – Improvement roadmap
