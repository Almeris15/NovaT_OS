# NovaT_OS – Agent Instructions

## Project Overview

64-bit x86 OS (bootloader + kernel + user mode + BTRFS). Two separate build systems: root `Makefile` builds the kernel, `user_programs/Makefile` builds user test programs.

## Toolchain

- **Cross-compiler**: `/home/user/gcc-15.2.0-nolibc/x86_64-linux` (hardcoded path in both Makefiles)
- **Assembler**: `/usr/bin/nasm`
- **Emulator**: `/usr/bin/qemu-system-x86_64`
- If the cross-compiler is missing, `make` will silently skip kernel compilation (build.sh) or fail at link time (Makefile).

## Build Commands

```bash
# Full kernel build (from repo root)
make clean && make

# User programs (separate Makefile, must run from user_programs/)
cd user_programs && make && cd ..

# Fast minimal build (for iteration/debugging)
make MINIMAL=1 DEBUG=1

# Debug build with VMM prints
make DEBUG=1 VMM_DEBUG=1

# Rebuild everything
make rebuild

# Build with log output
make build-log
```

**Critical**: User programs are built with a *separate* Makefile in `user_programs/`. They are **not** built by the root `make`. Both must be run to have a complete system.

## Run / Test

```bash
make run          # Launch in QEMU (framebuffer)
make run-serial   # Launch with serial output + debug log
make debug        # Launch paused for GDB (port 1234)
```

- `make run` delegates to `scripts/shell/run.sh` (checks `build/os.img` exists)
- `make debug` delegates to `scripts/shell/qemu-debug.sh` (starts QEMU paused, GDB on tcp:1234)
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

**Known issues**: Page faults in user mode sometimes panic instead of handling gracefully; DMA needs testing; Windows build script skips kernel compilation. Timer IRQ (IRQ0/PIT) now works and drives preemptive multitasking.

## Key Architecture Points

- **Kernel linked at 1 MiB** (`kernel/linker.ld`), user programs at `0x400000`
- **User program ABI**: x86-64 System V, `rdi=argc`, `rsi=argv`, entry at `0x400000`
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
