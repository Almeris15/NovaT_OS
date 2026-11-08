# NovaT_OS – Agent Instructions

## Project Overview

Experimental 64-bit x86 OS. The verified boot path is the BIOS loader in QEMU; user-mode and Btrfs code are not verified end-to-end. Two separate build systems: root `Makefile` builds the kernel image, and `user_prog/Makefile` builds user-program binaries without packaging them into the image.

## Toolchain

- **Cross-compiler**: `/home/user/gcc-15.2.0-nolibc/x86_64-linux` (hardcoded path in both Makefiles)
- **Assembler**: `/usr/bin/nasm`
- **Emulator**: `/usr/bin/qemu-system-x86_64`
- If the cross-compiler is missing, `make` will silently skip kernel compilation (build.sh) or fail at link time (Makefile).

## Build Commands

```bash
# Full kernel build (from repo root)
make clean && make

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

- `make run` delegates to `scripts/shell/run.sh` (checks `build/os.img` exists and selects display mode based on the QEMU build)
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

**Known issue**: Timer IRQ (IRQ0/PIT) causes double faults and is currently masked. The system boots via keyboard interrupts only. Do not expect timer-based preemption to work.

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

- Timer IRQ disabled (double fault on IRQ0)
- Preemptive multitasking/scheduler not yet running (per README)
- Btrfs parsing and `/mem` code are not integrated as a verified mounted filesystem in normal boot
- No dynamic linking for user programs (static only)

## Documentation

- `README.md` – Quick start and project overview
- `docs/QUICK_START.md` – Build, run, shell commands, test sequence
- `docs/PROJECT_STATUS.md` – Full status, roadmap, architecture
- `docs/USER_MODE_GUIDE.md` – User mode and demand paging details
- `docs/BTRFS_IMPLEMENTATION.md` – Btrfs architecture
