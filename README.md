# NovaT_OS

NovaT_OS is an experimental x86-64 operating system project. The custom BIOS and UEFI loaders reach the interactive kernel shell in separate headless QEMU profiles. Physical hardware has not been verified.

## What works today

- **64-bit Long Mode** – Protected mode with paging, GDT, IDT
- **Memory Management** – Virtual memory (4-level page tables), kernel heap allocator
- **Serial console** – COM1 output with boot diagnostics
- **Block storage** – Block cache, block layer, ATA PIO driver registered as `ata0`
- **Filesystems initialized** – Btrfs and devfs initializers run during boot (Btrfs not mounted as root)
- **Shell** – 18 built-in commands with interactive mode, reached via `[shell] ready` marker
- **Task scheduler (cooperative)** – Task creation and scheduler bootstrap run during boot
- **Cross-platform build system** – Docker and Makefile

The root build produces a raw BIOS disk image. The image boots through the project loader in the documented local QEMU profile and reaches the shell. The normal boot path leaves timer IRQ0 masked because timer delivery has caused a double fault. The BIOS loader passes a versioned E820 boot contract; the VM path has been tested with 32, 64, and 128 MiB RAM. The UEFI removable-media image uses OVMF and supplies the same normalized boot contract after exiting boot services.

Scheduler, user-mode, syscall, storage, VFS, and filesystem code is present in the source tree, but parts of it are not initialized by normal boot and have not been validated end-to-end. See [docs/STATUS_MATRIX.md](docs/STATUS_MATRIX.md) for the authoritative status of each subsystem.

## Build and run

### Required Tools (All Platforms)

- **NASM assembler** - <https://www.nasm.us/>
- **QEMU emulator** (x86_64) - <https://www.qemu.org/>
- **GNU Make** - Included with Xcode Command Line Tools (macOS) or apt/yum (Linux)

### Cross-Compiler Options

#### Option A: Native Toolchain (Linux/macOS)

```bash
# Ubuntu/Debian
sudo apt install nasm qemu-system-x86 make gcc

# macOS
brew install nasm qemu make gcc

# Fedora
sudo dnf install nasm qemu make gcc
```

#### Option B: Docker (Recommended for Windows & Simplified Workflow)

```bash
# Build the Docker image (first time only)
docker build -t novatos-build .

# Build kernel inside Docker container
docker run --rm -v $(pwd):/src novatos-build make

# Build user programs (directory is user_prog, not user_programs)
docker run --rm -v $(pwd):/src novatos-build bash -c "cd user_prog && make && cd .."

# Build and run in QEMU headless (foreground - recommended for Docker)
# Serial output goes to build/log/serial.log
docker run --rm -v $(pwd):/src novatos-build make run-serial

# Bounded smoke test (passes when the [shell] ready marker appears)
docker run --rm -v $(pwd):/src novatos-build make smoke-test

# UEFI image + test (requires OVMF.fd on the host)
docker run --rm -v $(pwd):/src novatos-build make uefi-image
docker run --rm -v $(pwd):/src novatos-build make uefi-smoke-test \
  OVMF=/usr/share/qemu/OVMF.fd
```

#### Option C: Windows Subsystem for Linux (WSL 2)

1. Install [WSL 2](https://learn.microsoft.com/en-us/windows/wsl/install)
2. Install dependencies in WSL terminal:

   ```bash
   sudo apt-get update
   sudo apt-get install nasm qemu-system-x86_64 make gcc
   ```

3. Or use the Docker approach within WSL (see below)

#### Option C: Docker in WSL 2 (Recommended Windows Workflow)

```bash
# From Windows PowerShell or WSL terminal
docker build -t novatos-build .

# Build kernel
docker run --rm -v /c/Users/pierr/Documents/GitHub/NovaT_OS:/src novatos-build make

# Build + run QEMU
docker run --rm -v /c/Users/pierr/Documents/GitHub/NovaT_OS:/src novatos-build make run
```

### Root Build

The root `Makefile` builds the kernel image; it does not build or install user programs.

```bash
make clean && make
cd user_prog && make
cd ..
# Run in QEMU
make run
```

Run the bounded BIOS/QEMU smoke test with `make smoke-test`; build and test the separate FAT removable-media image with `make uefi-image` and `make uefi-smoke-test`. The UEFI test defaults to `/usr/share/qemu/OVMF.fd` and accepts `OVMF=/path/to/OVMF.fd`. The Makefiles use host GNU tools by default; set `CROSS_COMPILE` or override `CC`, `LD`, and `OBJCOPY` for a cross-toolchain. `BUILD_DIR`, `OS_IMG`, `UEFI_IMG`, `IMAGE_SIZE_SECTORS`, and `QEMU` are configurable. The run target prefers `../qemu/build/qemu-system-x86_64` when present, otherwise it resolves `qemu-system-x86_64` from `PATH`. To see serial output, use `make run-serial`.

User-program sources have a separate build in [`user_prog/`](user_prog/). Building them does not add them to the OS image; end-to-end execution from the shell is not currently verified.

## Quick Start

### Build Kernel and User Programs

```bash
# Method 1: Native (Linux/macOS with cross-compiler installed)
make clean && make
cd user_prog && make
cd ..

# Method 2: Docker (all platforms)
docker run --rm -v $(pwd):/src novatos-build make

# Build user programs (Docker)
docker run --rm -v $(pwd):/src novatos-build bash -c "cd user_prog && make && cd .."
```

### Run in QEMU (Docker)

```bash
# Headless foreground run (container stays alive while QEMU runs)
docker run --rm -v $(pwd):/src novatos-build make run-serial

# Bounded smoke test (exits 0 when shell-ready marker is observed)
docker run --rm -v $(pwd):/src novatos-build make smoke-test
```

### Alternative: Full Build + Run (Docker one-liner)

```bash
docker run --rm -v $(pwd):/src novatos-build bash -c "make clean && make && make run-serial"
```

### In the Kernel Shell

```bash
> help                    # Show 18 commands
> top                     # Show tasks and memory
> exec /test_signals      # Run signal test
> exec /test_pipes        # Run pipe test
> exec /test_fork         # Run process creation test
> exec /test_args_env     # Test arguments and environment variables
> exec /test_files        # Test file I/O operations
> ls /                    # List root directory
> mem                     # Show memory statistics
> date                    # Show system uptime
```

## File Tree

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
```

## Shell Commands

```bash
help clear mem ps top date ls cd pwd mkdir cat touch rm echo exec kill testpipe testdev
```

## Syscalls

| Syscall | Purpose |
| --------- | --------- |
| SYS_EXIT (0) | Exit process |
| SYS_WRITE (1) | Write to fd |
| SYS_READ (2) | Read from fd |
| SYS_GETPID (3) | Get process ID |
| SYS_YIELD (4) | Yield CPU |
| SYS_OPEN (5) | Open file |
| SYS_CLOSE (6) | Close fd |
| SYS_STAT (7) | Get file stat |
| SYS_UNLINK (8) | Remove file |
| SYS_EXEC (9) | Execute program |
| SYS_EXEC_WITH_ARGS (10) | Execute with argc/argv |
| SYS_FORK (11) | Create process (CoW) |
| SYS_WAIT (12) | Wait for child |
| SYS_KILL (13) | Send signal |
| SYS_SIGNAL (14) | Register signal handler |
| SYS_PIPE (15) | Create pipe |
| SYS_MMAP (16) | Map memory |
| SYS_MUNMAP (17) | Unmap memory |
| SYS_SETSID (18) | Create session |
| SYS_SETPGID (19) | Set process group |
| SYS_GETPGID (20) | Get process group |
| SYS_TCGETPGRP (21) | Get process group |
| SYS_TCSETPGRP (22) | Set process group |
| SYS_MPROTECT (23) | Memory protection |
| SYS_DLOPEN (24) | Dynamic load |
| SYS_DLSYM (25) | Dynamic symbol |
| SYS_DLCLOSE (26) | Dynamic close |
| SYS_CAP_CREATE (27) | Create capability |
| SYS_CAP_GRANT (28) | Grant capability |
| SYS_CAP_REVOKE (29) | Revoke capability |
| SYS_IPC_SEND (30) | IPC send |
| SYS_IPC_RECV (31) | IPC receive |
| SYS_IPC_CALL (32) | IPC call |
| SYS_IPC_NOTIFY (33) | IPC notify |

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
- **[docs/ROADMAP.md](docs/ROADMAP.md)** – milestones toward VM and bare-metal boot
- **[docs/BOOT_CONTRACT.md](docs/BOOT_CONTRACT.md)** – BIOS/UEFI boot contract
- **[docs/DEPLOYMENT.md](docs/DEPLOYMENT.md)** – deployment limitations
- **[docs/IMPLEMENTATION.md](docs/IMPLEMENTATION.md)** – source-tree map and integration status
- **[docs/BTRFS_IMPLEMENTATION.md](docs/BTRFS_IMPLEMENTATION.md)** – Btrfs implementation details
- **[docs/BTRFS_QUICK_REFERENCE.md](docs/BTRFS_QUICK_REFERENCE.md)** – Btrfs quick reference
- **[user_prog/README.md](user_prog/README.md)** – User program examples

## Current limitations

- BIOS and OVMF UEFI boot are VM-tested only; no physical-machine firmware or device compatibility is claimed.
- No physical reference machine has been tested. Generic bare-metal compatibility is not claimed.
- Timer-based preemption is disabled.
- Normal boot does not initialize the block/ATA and VFS stack or mount Btrfs.
- User programs are built separately and are not packaged into the boot image.
- `make iso` and `make bootable` produce artifacts but do not establish supported CD/USB boot paths. See [deployment limitations](docs/DEPLOYMENT.md).
- Btrfs is read-only for root; writes go to `/mem` (memfs overlay) via Phase 1 in-memory CoW.

The intended end goal and acceptance criteria are in the [roadmap](docs/ROADMAP.md)

## Status

### ✅ Verified by `make smoke-test`

- ✅ Bootloader (BIOS LBA) — reaches shell-ready marker
- ✅ 64-bit kernel (long mode, paging, GDT/IDT)
- ✅ Serial console (COM1)
- ✅ VGA text console
- ✅ Paging / VMM / frame allocator
- ✅ Kernel heap allocator
- ✅ Block cache layer
- ✅ Block device layer
- ✅ ATA PIO driver (registered as `ata0`)
- ✅ Btrfs initializer runs during boot (not mounted as root)
- ✅ devfs initializer runs during boot
- ✅ Task scheduler (cooperative bootstrap)
- ✅ Shell — 18 built-in commands

See [docs/STATUS_MATRIX.md](docs/STATUS_MATRIX.md) for the complete feature × {implemented, initialized in boot, tested end-to-end} matrix.

### ⚠️ Known Issues

- ⚠️ Timer-based preemption is disabled (IRQ0 masked during boot)
- ⚠️ Normal boot does not initialize VFS or syscalls
- ⚠️ DMA needs testing
- ⚠️ Page faults in user mode sometimes panic instead of handling gracefully
- ⚠️ Btrfs is read-only for root; writes go to `/mem` (memfs overlay)
- ⚠️ No dynamic linking for user programs (static only)
- ⚠️ User programs are built separately and are not packaged into the boot image
