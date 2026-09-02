# NovaT OS – 64-bit Operating System

A modern x86-64 OS with preemptive multitasking, BTRFS filesystem, user-mode execution, signals, and IPC.

## Features

- **64-bit Long Mode** – Protected mode with paging, GDT, IDT, demand paging
- **Multitasking** – Priority-based scheduler with time-slice preemption
- **Memory Management** – Virtual memory (4-level page tables), heap allocator, demand paging
- **Filesystem** – BTRFS with VFS abstraction (read support)
- **User Mode** – Ring 3 execution with 50+ syscalls
- **IPC & Signals** – Pipes, signal framework (20+ signal types), environment variables
- **Device Files** – /dev/null, /dev/zero, /dev/random, /dev/ttyN
- **Shell** – 18 built-in commands with interactive mode
- **Process Control** – fork() with copy-on-write, exec(), kill()
- **ELF Loading** – Execute 64-bit user programs with argc/argv
- **Standard Library** – printf, malloc, string functions, syscall wrappers

## Prerequisites

**Required:**

- NASM assembler
- QEMU (x86_64)
- Cross-compiler: `/home/user/gcc-15.2.0-nolibc/x86_64-linux`
- GNU Make

**Linux/macOS Installation:**

```bash
# Ubuntu/Debian
sudo apt install nasm qemu-system-x86 make gcc

# macOS
brew install nasm qemu make gcc
```

**Windows:**

- Install NASM, QEMU, and use WSL2 or MSYS2 with the cross-compiler

## Quick Start

```bash
# Build kernel and user programs
make clean && make
cd user_programs && make
cd ..

# Run in QEMU
make run
```

In the kernel shell:

```bash
> help                    # Show 18 commands
> top                     # Show tasks and memory
> exec /test_signals      # Run signal test
> exec /test_pipes        # Run pipe test
```

## Documentation

- **[docs/PROJECT_STATUS.md](docs/PROJECT_STATUS.md)** – Full project status and architecture
- **[docs/QUICK_START.md](docs/QUICK_START.md)** – Quick build and test guide
- **[docs/IMPLEMENTATION.md](docs/IMPLEMENTATION.md)** – Technical details
- **[docs/USER_MODE_GUIDE.md](docs/USER_MODE_GUIDE.md)** – User mode and demand paging
- **[docs/DEPLOYMENT.md](docs/DEPLOYMENT.md)** – Deployment instructions
- **[user_programs/README.md](user_programs/README.md)** – User program examples

## Project Structure

```bash
kernel/
├── shell.c          – 18 commands
├── task.c           – Process management
├── paging.c         – Memory management
├── syscall.c        – 50+ syscalls
└── fs/              – BTRFS filesystem

user_programs/      – Test programs
├── test_signals.c   – Signal handling
├── test_pipes.c     – IPC with pipes
├── test_fork.c      – Process creation
├── test_args_env.c  – Arguments/env vars
└── test_files.c     – File I/O

bootloader/         – 16-bit boot code
scripts/            – Build scripts
docs/               – Documentation
```

## Shell Commands

```bash
help clear mem ps top date ls cd pwd mkdir cat touch rm echo exec kill testpipe testdev
```

## Syscalls

| Syscall | Purpose |
| --------- | --------- |
| SYS_SIGNAL (37) | Register signal handler |
| SYS_KILL (41) | Send signal to process |
| SYS_PIPE (33) | Create pipe for IPC |
| SYS_GETENV (42) | Get environment variable |
| SYS_SETENV (43) | Set environment variable |

## Status

**Working:**

- ✅ Bootloader (BIOS LBA, 198 sectors)
- ✅ 64-bit kernel (long mode, paging, GDT/IDT)
- ✅ VGA console with front page display
- ✅ Keyboard interrupts (IRQ1) and shell
- ✅ Signal framework, pipe IPC, device files
- ✅ Copy-on-write fork, environment variables
- ✅ Enhanced shell (18 commands)
- ✅ 5 test programs

**Known Issues:**

- ⚠️ Timer IRQ (IRQ0) disabled – causes double faults (see **Timer IRQ Issue** below)
- ⚠️ Scheduler not running (no preemptive multitasking yet)

## Timer IRQ Issue

The timer interrupt (IRQ0 from PIT) currently causes a double fault exception when fired by real hardware. The manual `int $0x20` instruction works perfectly, but hardware timer events fail during interrupt processing. This is likely due to:

- Stack alignment or corruption in the IRQ dispatch assembly
- Interrupt frame format issues specific to hardware delivery timing
- CPU state synchronization with QEMU

**Workaround:** Timer remains masked; system uses keyboard interrupts instead.

**Fix Required:** Debug the `irq_common` assembly routine in `kernel/idt.asm` to identify stack/memory corruption during hardware IRQ delivery.
