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
cd user_prog && make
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

- **[docs/PROJECT_STATUS.md](docs/PROJECT_STATUS.md)** – Full project status and roadmap
- **[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md)** – System architecture diagrams
- **[docs/QUICK_START.md](docs/QUICK_START.md)** – Quick build and test guide
- **[docs/DEBUGGING.md](docs/DEBUGGING.md)** – Debugging guide (GDB, serial, IRQ)
- **[docs/BTRFS_ONDISK_FORMAT.md](docs/BTRFS_ONDISK_FORMAT.md)** – Btrfs on-disk format
- **[docs/USER_MODE_GUIDE.md](docs/USER_MODE_GUIDE.md)** – User mode and demand paging
- **[docs/DRIVER_DEVELOPMENT.md](docs/DRIVER_DEVELOPMENT.md)** – Driver development guide
- **[docs/IMPROVEMENT_PLAN.md](docs/IMPROVEMENT_PLAN.md)** – Detailed improvement roadmap
- **[docs/IMPROVEMENT_PLAN_NO_RETRO.md](docs/IMPROVEMENT_PLAN_NO_RETRO.md)** – Philosophy-aligned roadmap
- **[docs/LONG_TERM_VISION.md](docs/LONG_TERM_VISION.md)** – Long-term vision (3-5 years)
- **[docs/RUST_MIGRATION_PLAN.md](docs/RUST_MIGRATION_PLAN.md)** – C → Rust migration plan
- **[user_prog/README.md](user_prog/README.md)** – User program examples

## Project Structure

```bash
kernel/
├── arch/x86_64/kernel_entry.asm  64-bit entry point
├── arch/x86_64/gdt.c/.h/.asm     Global Descriptor Table
├── arch/x86_64/idt.c/.h/.asm     Interrupt Descriptor Table
├── arch/x86_64/pic.c/.h          PIC remap + interrupt control
├── arch/x86_64/tss.c/.h          Task State Segment
├── arch/x86_64/syscall.c/.h/.asm System call interface
├── init/kernel.c                 Main kernel init (kmain_init)
├── mm/paging.c/.h                Page frame allocator
├── mm/heap.c/.h                  Kernel heap allocator
├── mm/vmm.c/.h                   Virtual memory manager
├── mm/cow.c/.h                   Copy-on-write
├── task/task.c/.h                Task management + scheduler
├── task/signal.c/.h              Signal framework
├── task/sync.c/.h                Synchronization primitives
├── task/ipc.c/.h                 Message queues / IPC
├── task/pipe.c/.h                Pipe IPC
├── task/capability.c/.h          Capability table
├── drivers/ata.c/.h              ATA PIO/DMA driver
├── drivers/block.c/.h            Block device layer
├── drivers/block_cache.c/.h      LRU block cache
├── drivers/console.c/.h          VGA text mode
├── drivers/framebuffer.c/.h      Framebuffer driver
├── drivers/keyboard.c/.h         PS/2 keyboard driver
├── drivers/pci.c/.h              PCI enumeration
├── drivers/serial.c/.h           COM1 serial port
├── drivers/timer.c/.h            PIT timer driver
├── exec/elf.c/.h                 ELF loader
├── exec/usermode.c/.h            User mode transitions
├── lib/crypto.c/.h               BLAKE2B implementation
├── lib/debug.c/.h                Debug logging
├── lib/panic.c/.h                Error handling
├── lib/string.c/.h               String utilities
├── lib/libc.c/.h                 Minimal libc
├── shell/shell.c/.h              Interactive shell
├── shell/minimal_shell.c         Minimal shell
├── fs/vfs.c/.h                   Virtual filesystem
├── fs/devfs.c/.h                 Device filesystem
├── fs/btrfs/btrfs.c/.h           Btrfs filesystem
├── fs/btrfs/btrfs_tree.c/.h      B-tree navigation
├── fs/btrfs/btrfs_trans.c/.h     Btrfs transactions
└── linker.ld                     Kernel linker script (linked at 1MiB)
```

user_prog/            – Test programs
├── libc/              – User-mode libc
│   ├── libc.c
│   └── libc.h
├── test_signals.c   – Signal handling
├── test_pipes.c     – IPC with pipes
├── test_fork.c      – Process creation
├── test_args_env.c  – Arguments/env vars
├── test_files.c     – File I/O
├── calc.c           – Calculator
├── fileutil.c       – File utilities
├── editor.c         – Text editor
├── test_mmap.c      – mmap tests
└── test_dlopen.c    – Dynamic linking tests

bootloader/         – 16-bit boot code
scripts/            – Build scripts
docs/               – Documentation

## Shell Commands

```bash
help clear mem ps top date ls cd pwd mkdir cat touch rm echo exec kill testpipe testdev
```

## Syscalls

| Syscall | Purpose |
| --------- | --------- |
| SYS_EXEC (9) | Execute program |
| SYS_EXEC_WITH_ARGS (10) | Execute with argc/argv |
| SYS_FORK (11) | Fork process |
| SYS_WAIT (12) | Wait for child |
| SYS_KILL (13) | Send signal |
| SYS_SIGNAL (14) | Register signal handler |
| SYS_PIPE (15) | Create pipe for IPC |
| SYS_GETENV (not in kernel) | Get env var via libc |
| SYS_SETENV (not in kernel) | Set env var via libc |

## Status

**Working:**

- ✅ Bootloader (BIOS LBA, 198 sectors)
- ✅ 64-bit kernel (long mode, paging, GDT/IDT)
- ✅ VGA console with front page display
- ✅ Timer IRQ (IRQ0) + keyboard interrupts (IRQ1) and shell
- ✅ **Preemptive multitasking** with priority-based scheduler
- ✅ Signal framework, pipe IPC, device files
- ✅ Copy-on-write fork, environment variables
- ✅ Enhanced shell (18 commands)
- ✅ 5 test programs
- ✅ ATA Bus Master DMA, block cache, /dev/random+urandom
- ✅ BTRFS Phase 1 in-memory write support

**Known Issues:**

- ⚠️ DMA needs testing
- ⚠️ Page faults in user mode sometimes panic instead of handling gracefully
- ⚠️ Btrfs is read-only for root; writes go to `/mem` (memfs overlay)
