# NovaT OS – 64-bit Hybrid Kernel Operating System

A x86-64 OS featuring a bootloader, preemptive multitasking kernel, Btrfs filesystem support, and user-mode program execution via ELF loading.

## Key Features

- **64-bit Kernel** — Long mode with paging, GDT, IDT, and exception handling
- **Multitasking** — Priority-based scheduler with time-slice preemption
- **Memory Management** — Virtual memory (4-level page tables), heap allocator, demand paging
- **Block I/O** — ATA disk driver with read support
- **Filesystem** — Btrfs tree traversal and file reading
- **Synchronization** — Spinlocks, mutexes, semaphores with blocking I/O
- **User Mode** — Ring 3 privilege, syscall interface, task isolation
- **ELF Loading** — Load and execute user programs from disk
- **Minimal libc** — Syscall wrappers and standard library functions
- **Shell** — Interactive command-line for filesystem exploration

## Prerequisites

### Ubuntu/Debian Linux
```bash
# Install required tools
sudo apt update
sudo apt install nasm qemu-system-x86 genisoimage

# Cross-compiler (already installed if in ~/gcc-15.2.0-nolibc/)
# Path: /home/user/gcc-15.2.0-nolibc/x86_64-linux
```

### Other Linux/macOS
- NASM assembler: `nasm`
- QEMU: `qemu-system-x86_64`
- x86_64 cross-compiler: `x86_64-elf-gcc` and `x86_64-elf-ld`
- ISO creation (optional): `genisoimage` or `mkisofs`
- Bash shell and GNU make

### Windows PowerShell
- NASM assembler: <https://www.nasm.us/>
- QEMU: <https://www.qemu.org/>
- x86_64-elf-gcc and x86_64-elf-ld cross-compiler (or build via MSYS2)

## Project Structure

```
bootloader/
├── boot.asm          — 16-bit MBR, loads kernel to 0x10000
kernel/
├── kernel.c          — kmain(), boot messages, task creation
├── kernel_entry.asm  — 64-bit entry point, GDT/IDT setup
├── task.{c,h}        — Task management, scheduler, priority queue
├── timer.{c,h}       — PIT timer at 100 Hz, sleep/wake integration
├── sync.{c,h}        — Spinlock, mutex, semaphore with blocking
├── paging.{c,h}      — Page frame allocator
├── vmm.{c,h}         — Virtual memory manager, page tables
├── shell.{c,h}       — Interactive shell with commands
├── elf.{c,h}         — ELF parser and loader for user programs
├── libc.{c,h}        — Syscall wrappers, stdlib functions
├── block.{c,h}       — Block device abstraction
├── fs/
│   ├── vfs.{c,h}     — Virtual filesystem interface
│   ├── btrfs.{c,h}   — Btrfs filesystem operations
│   └── btrfs_tree.{c,h} — B-tree node traversal
├── drivers/
│   └── ata.{c,h}     — ATA disk driver
├── heap.{c,h}        — Dynamic memory allocation
├── console.{c,h}     — VGA text output
├── keyboard.{c,h}    — PS/2 keyboard driver
├── serial.{c,h}      — COM1 debug output
├── gdt.{c,asm}       — Global descriptor table
├── idt.{c,asm}       — Interrupt descriptor table
└── linker.ld         — Kernel linker script
scripts/
├── build.ps1         — Build on Windows
├── build.sh          — Build on Linux/macOS
├── run.ps1           — Run in QEMU (Windows)
├── run.sh            — Run in QEMU (Linux/macOS)
├── make-iso.sh       — Create bootable ISO image
├── make-bootable.sh  — Create bootable USB image
└── clean.ps1         — Remove build artifacts
Makefile              — Build system (recommended)
docs/
├── DEPLOYMENT.md     — Deployment guide for physical hardware
└── ...               — Detailed implementation docs
```

## Quick Start

### Using Makefile (Recommended)

```bash
cd ~/NovaT_OS

# Build the OS
make all

# Run in QEMU (terminal display)
make run

# Run with serial output
make run-serial

# Create bootable ISO
make iso

# Create bootable USB image
make bootable

# Show all available targets
make info
```

### Windows PowerShell

```powershell
cd C:\Users\YourUser\...\NovaT_OS
.\scripts\build.ps1
.\scripts\run.ps1
```

### Linux/macOS Bash (Legacy scripts)

```bash
cd ~/path/to/NovaT_OS
./scripts/build.sh
./scripts/run.sh
```

### Expected Output

```
=== NovaT 64-bit Kernel ===
✓ Boot Complete
✓ Long Mode ENABLED
✓ GDT + IDT Active
✓ Paging Allocator Ready
✓ Heap Allocator Ready

Initializing Timer (PIT)...
✓ Timer @ 100 Hz

Initializing Keyboard...
✓ Keyboard IRQ1 Ready

Initializing Storage + Filesystem...
✓ Filesystem Mounted (Btrfs)

Starting scheduler with 6 tasks...
```

The kernel displays four concurrent tasks (blink, writer, counter, debug) and an interactive shell.

## Architecture

### Boot Sequence

1. **BIOS** → Loads bootloader (512 bytes)
2. **boot.asm** → Real mode → Protected mode → Long mode
3. **kernel_entry.asm** → GDT/IDT → Call kmain()
4. **kmain()** → Initialize subsystems → Start scheduler

### Task Scheduling

- **Round-robin with priority** — Highest-priority ready task runs
- **Time-slice preemption** — Default 50ms; switch on expiry
- **Sleep/wake queues** — Timer-driven task wakeup
- **Blocking I/O** — Semaphores/mutexes park tasks; scheduler skips
- **Priority aging** — Boost inactive tasks periodically (prevent starvation)

### Memory Layout

```
User Space (Task-local)
├── Code & data (from ELF)
└── Stack (demand-paged)

Kernel Space (0xFFFF800000000000+)
├── Kernel code/data
├── Heap (4 MB @ 0xFFFF800001000000)
├── Page tables
└── Per-CPU stacks
```

## Implemented Syscalls

| Syscall | Number | Args | Returns | Purpose |
|---------|--------|------|---------|---------|
| `exit()` | 0 | code | — | Terminate task |
| `write()` | 1 | fd, buf, count | bytes written | Output to console |
| `read()` | 2 | fd, buf, count | bytes read | Input (stub) |
| `getpid()` | 3 | — | pid | Get task ID |
| `yield()` | 4 | — | 0 | Force reschedule |

### Using libc from User Code

```c
#include "libc.h"

int main(void) {
    pid_t my_id = getpid();
    write(1, "Hello from user mode!\n", 22);
    exit(0);
    return 0;
}
```

Compile with:
```bash
x86_64-elf-gcc -ffreestanding -fno-pic -nostdlib -c program.c -o program.o
x86_64-elf-ld -Ttext=0x400000 program.o -o program
```

## Shell Commands

The kernel includes an interactive shell with commands:

- `help` — List available commands
- `clear` — Clear screen
- `mem` — Display memory info
- `ls <path>` — List directory (supports Btrfs and /mem)
- `cat <path>` — Read file contents
- `touch <path>` — Create empty file (use /mem/...)
- `rm <path>` — Remove file (use /mem/...)
- `echo [text] [> | >>] <path>` — Print or write text; only /mem paths are writable. Use `>` to overwrite, `>>` to append.
 - `exec <path>` — Load and schedule a user-mode ELF64 program

Example:
```
> ls /
inode=5 ino=256  fs_hello.txt
inode=6 ino=257  data.bin
> cat /fs_hello.txt
Hello from Btrfs!
```

User programs:
- Place an ELF64 binary on the disk image and run `exec /path/to/program`. The kernel maps PT_LOAD segments into user space and enters Ring 3 on schedule.

Volatile writable overlay:
- Files under `/mem/...` are stored in-memory and lost on reboot. Use `touch` and `echo` to create/write, and `rm` to remove.

