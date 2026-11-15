# NovaT_OS Architecture Documentation

**Last Updated:** September 4, 2026

---

## Table of Contents

| # | Section | Description |
| --- | --------- | ------------- |
| 0 | [Source Tree Map](#0-source-tree-map) | Kernel directory layout and source file locations |
| 1 | [Memory Layout](#1-memory-layout) | Virtual address space, page tables, kernel/user split |
| 2 | [Boot Flow](#2-boot-flow) | BIOS → Bootloader → Kernel init sequence |
| 3 | [Interrupt & Exception Flow](#3-interrupt--exception-flow) | IDT gates, IRQ routing, timer/keyboard handlers |
| 4 | [Syscall Flow](#4-syscall-flow-syscallsysret) | SYSCALL/SYSRET convention, user→kernel transition |
| 5 | [Scheduler & Task Switching](#5-scheduler--task-switching) | Preemptive multitasking, priority scheduling, context switch |
| 6 | [Memory Management](#6-memory-management) | Page frame allocator, heap, VMM, CoW fork |
| 7 | [Filesystem Architecture](#7-filesystem-architecture) | VFS, BTRFS, MemFS, DevFS |
| 8 | [Signal & IPC Architecture](#8-signal--ipc-architecture) | Signals, pipes, message queues, synchronization |
| 9 | [Device Driver Model](#9-device-driver-model) | Block devices, character devices, PCI enumeration |
| 10 | [Key Data Structures](#10-key-data-structures) | Task, irq_frame, context, capability, page_table |
| 11 | [Build System](#11-build-system) | Makefile variables, targets, cross-compiler |
| 12 | [Debugging](#12-debugging) | GDB, serial logging, COM1 breadcrumbs |
| 13 | [Known Limitations](#13-known-limitations) | Current limitations and known issues |
| 14 | [Revision History](#14-revision-history) | Document change log |

---

## 0. Source Tree Map

```text
NovaT_OS/
├── kernel/
│   ├── arch/x86_64/          # Architecture-specific code (x86-64)
│   │   ├── gdt.c/.h/.asm     # Global Descriptor Table
│   │   ├── idt.c/.h/.asm     # Interrupt Descriptor Table
│   │   ├── pic.c/.h          # Programmable Interrupt Controller
│   │   ├── apic.h            # Local APIC access (read-only)
│   │   ├── cpuid.h           # CPUID access
│   │   ├── tss.c/.h          # Task State Segment
│   │   ├── syscall.c/.h/.asm # SYSCALL/SYSRET interface
│   │   └── kernel_entry.asm  # 64-bit kernel entry point
│   ├── boot/
│   │   └── boot_contract.h   # Bootloader-kernel contract (memory map, symbols)
│   ├── init/                 # Kernel entry and boot sequence
│   │   ├── kernel.c          # kmain_init(), scheduler_bootstrap()
│   │   └── panic.c           # Kernel panic handler
│   ├── mm/                   # Memory management
│   │   ├── paging.c/.h       # Page frame allocator
│   │   ├── heap.c/.h         # Kernel heap allocator
│   │   ├── vmm.c/.h          # Virtual memory manager (paging, faults)
│   │   └── cow.c/.h          # Copy-on-write fork support
│   ├── task/                 # Task management and scheduler
│   │   ├── task.c            # Task creation, scheduler_tick(), context switch
│   │   ├── signal.c/.h       # Signal delivery and handling
│   │   ├── sync.c/.h         # Spinlocks, mutexes, semaphores
│   │   ├── ipc.c/.h          # Message queues / IPC
│   │   └── pipe.c/.h         # Pipe IPC
│   ├── ipc/                  # Capability-based IPC
│   │   ├── capability.c/.h   # Capability table, endpoint management (merged)
│   │   ├── message.c/.h      # IPC message structures
│   │   ├── endpoint.c/.h     # Endpoint objects (send/recv queues)
│   │   └── portal.c/.h       # Portal IPC
│   ├── fs/                   # Filesystems
│   │   ├── vfs.c/.h          # Virtual filesystem layer
│   │   ├── devfs.c/.h        # Device filesystem (/dev)
│   │   └── btrfs/            # Btrfs filesystem
│   │       ├── btrfs.c/.h    # Btrfs superblock, inode lookup
│   │       ├── btrfs_tree.c/.h # B-tree navigation
│   │       └── btrfs_trans.c/.h # Transaction layer (WAL + extent allocation)
│   ├── drivers/              # Device drivers
│   │   ├── ata.c/.h          # ATA PIO/DMA block driver
│   │   ├── block.c/.h        # Block device layer
│   │   ├── block_cache.c/.h  # LRU block cache
│   │   ├── console.c/.h      # VGA text console
│   │   ├── framebuffer.c/.h  # Framebuffer driver
│   │   ├── keyboard.c/.h     # PS/2 keyboard
│   │   ├── serial.c/.h       # COM1 serial port
│   │   ├── timer.c/.h        # PIT timer
│   │   ├── acpi.c/.h         # ACPI table parsing
│   │   ├── pci.c/.h          # PCI enumeration
│   │   ├── nvme.c/.h         # NVMe controller
│   │   └── ... (future: xhci, i915, hda)
│   ├── exec/                 # ELF loader and user mode
│   │   ├── elf.c/.h          # ELF64 loader (file + memory buffer)
│   │   └── usermode.c/.h     # User-mode transitions (iretq frame setup)
│   ├── lib/                  # Kernel-side libraries
│   │   ├── string.c/.h       # String utilities
│   │   ├── libc.c/.h         # Minimal kernel-side libc shim
│   │   ├── crypto.c/.h       # BLAKE2B-256
│   │   └── debug.c/.h        # Debug logging
│   ├── shell/                # Interactive shell
│   │   ├── shell.c/.h        # Shell command loop
│   │   └── minimal_shell.c   # Minimal shell (MINIMAL builds)
│   ├── debug/                # Kernel debugging (excluded from default build)
│   │   ├── kgdb.c/.h         # GDB remote serial protocol stub
│   │   └── kdump.c/.h        # Kernel crash dump infrastructure
│   ├── include/              # Public headers mirroring source layout
│   │   ├── types.h           # Basic type definitions
│   │   ├── errno.h           # Error codes
│   │   ├── kernel.h          # Master kernel header
│   │   ├── panic.h           # PANIC() macro
│   │   ├── debug.h           # Debug logging API
│   │   ├── string.h          # String declarations
│   │   ├── arch/x86_64/      # Architecture headers (cpuid, msr, apic, etc.)
│   │   ├── fs/vfs.h          # VFS interface
│   │   ├── fs/devfs.h        # Device filesystem interface
│   │   ├── mm/paging.h       # Page frame allocator
│   │   ├── mm/vmm.h          # VMM interface
│   │   ├── mm/heap.h         # Heap allocator
│   │   ├── mm/frame.h        # Frame management
│   │   ├── task/task.h       # Task control block (task_t)
│   │   ├── task/scheduler.h  # Scheduler API
│   │   ├── task/signal.h     # Signal API
│   │   ├── task/ipc.h        # IPC API
│   │   ├── capability/capability.h # Capability table and IPC messages
│   │   ├── capability/endpoint.h   # Endpoint object
│   │   ├── capability/message.h    # IPC message
│   │   ├── exec/elf.h        # ELF loader API
│   │   ├── drivers/serial.h  # Serial driver
│   │   ├── drivers/timer.h   # Timer driver
│   │   └── ... (mirrors source subdirectories)
│   └── linker.ld             # Kernel linker script (linked at 1MiB)
├── user_prog/                # User programs (built separately)
│   ├── libc/                 # User-space libc (distinct from kernel/lib/libc.c)
│   │   ├── libc.c            # Full user-space libc with syscall wrappers
│   │   └── libc.h            # User-space libc header
│   ├── hello.c               # Example user program (embedded into kernel image)
│   ├── fibonacci.c           # Example user program
│   ├── test.c                # Example user program
│   └── ... (more user programs)
├── bootloader/
│   └── boot.asm              # BIOS bootloader (MBR + stage 2)
├── Makefile                  # Root kernel build
├── toolchain.mk              # Toolchain auto-detection and flags
├── Dockerfile                # Build environment (ubuntu:24.04)
└── AGENTS.md                 # Agent instructions
```

### Key Layout Decisions

| Area | Location | Notes |
| ------ | ---------- | ------- |
| Capability/IPC | `kernel/ipc/` | Merged from `kernel/task/capability.*`; single implementation |
| Debug stubs | `kernel/debug/` | `kgdb.c`, `kdump.c`; excluded from default build (`DEBUG=1`) |
| Boot contract | `kernel/boot/boot_contract.h` | Shared bootloader↔kernel contract |
| Kernel libc | `kernel/lib/libc.c` | Minimal shim; user programs use `user_prog/libc/libc.c` |
| User programs | `user_prog/` | Built separately; not packaged into OS image |

### Include Path Convention

Headers live in `kernel/include/` mirroring the source subdirectories:

- Source: `kernel/mm/vmm.c` → Header: `kernel/include/mm/vmm.h`
- Source: `kernel/fs/btrfs/btrfs_trans.c` → Header: `kernel/include/fs/btrfs/btrfs_trans.h` (if exists)
- Source: `kernel/ipc/capability.c` → Header: `kernel/include/capability/capability.h`

The Makefile adds `-I` flags for each `kernel/include/<subsystem>/` directory plus each source subsystem directory (`-I$(MM_DIR)`, `-I$(TASK_DIR)`, etc.) to support both `<mm/vmm.h>` style and `"capability.h"` style includes.

---

## 1. Memory Layout

```bash
┌─────────────────────────────────────────────────────────────┐
│ 0xFFFFFFFFFFFFFFFF                                          │
│                    Kernel Space (Shared)                    │
│ 0xFFFF800000000000 ── KERNEL_BASE (higher-half direct map)  │
├─────────────────────────────────────────────────────────────┤
│                                                             │
│                    Unmapped / Guard Region                  │
│                                                             │
├─────────────────────────────────────────────────────────────┤
│ 0x0000800000000000 ── USER_SPACE_LIMIT                      │
│                    User Space (Per-Task)                    │
│  ┌─────────────────────────────────────────────────────┐    │
│  │ User Stack (grows down)                             │    │
│  │  ─────────────────────────────────────────────────  │    │
│  │ Guard Page (unmapped)                               │    │
│  │  ─────────────────────────────────────────────────  │    │
│  │ Heap (grows up, demand-paged)                       │    │
│  │  ─────────────────────────────────────────────────  │    │
│  │ BSS / Data / Text (ELF segments)                    │    │
│  └─────────────────────────────────────────────────────┘    │
│ 0x0000000000400000 ── User program load address             │
└─────────────────────────────────────────────────────────────┘
```

### Key Addresses

| Symbol | Value | Description |
| -------- | ------- | ------------- |
| `KERNEL_BASE` | `0xFFFF800000000000` | Higher-half kernel mapping base |
| `USER_STACK_TOP` | `0x00007FFFFFFFFFFF` | Top of user stack |
| `USER_STACK_SIZE` | `2MB` (max 8MB) | Initial stack reservation with guard page |
| `USER_PROGRAM_BASE` | `0x400000` | ELF load address |
| `PHYS_MEMORY_START` | `0x100000` | Physical memory after kernel |
| `PHYS_MEMORY_END` | `0x10000000` | 256MB limit (bitmap allocator) |
| `HEAP_VADDR` | `0xFFFF800001000000` | Kernel heap virtual address |

### Page Table Structure (4-Level Paging)

```bash
PML4 (512 entries) → PDPT (512 entries) → PD (512 entries) → PT (512 entries) → 4KB Page
     [511]                [511]              [511]             [511]
   Kernel Space       Kernel Space       Kernel Space      Kernel Space
   (256-511)          (256-511)          (256-511)         (256-511)

   User Space         User Space         User Space        User Space
   (0-255)            (0-255)            (0-255)           (0-255)
```

IST1 (Interrupt Stack Table) is used for the Double Fault handler (vector 8) to prevent triple faults on corrupted stacks.

---

## 2. Boot Flow

```bash
┌─────────────┐
│    BIOS     │
│   / QEMU    │
└──────┬──────┘
       │
       ▼
┌──────────────────┐
│  Bootloader      │  (bootloader/boot.asm)
│  - Stage 1 (MBR) │  - Real mode, loads stage 2
│  - Stage 2       │  - Protected mode, LBA reads
│    - A20 enable  │  - Long mode, paging setup
│    - GDT load    │  - Copies kernel to 1MiB
│    - Paging      │  - Jumps to kernel_entry
└────────┬─────────┘
         │
         ▼
┌────────────────────────┐
│  Kernel Entry          │  (kernel/kernel_entry.asm)
│  - Install GDT/IDT     │
│  - Jump to kmain()     │
└───────────┬────────────┘
            │
            ▼
┌──────────────────────────────────────────┐
│  kmain_init()                             │  (kernel/kernel.c)
│                                          │
│  1.  serial_init(), console_init()       │  - COM1, VGA
│  2.  PIC mask all IRQs                   │  - Safety during init
│  3.  paging_init_allocator()             │  - Page frame allocator
│  4.  vmm_init()                          │  - Virtual memory manager
│  5.  Map kernel heap pages               │  - 4MB at 0xFFFF800001000000
│  6.  heap_init()                         │  - Kernel heap allocator
│  7.  block_cache_init()                  │  - 64-entry LRU cache
│  8.  block_init()                        │  - Block device layer
│  9.  ata_init()                          │  - ATA PIO/DMA driver
│ 10.  ata_register_block_device("ata0")   │
│ 11.  btrfs_init()                        │  - Btrfs filesystem support (registered with VFS, not mounted)
│ 12.  vfs_init()                          │  - Virtual filesystem layer
│  13.  syscall_init()                     │  - SYSCALL interface (EFER.SCE, MSRs)
│  14.  devfs_init()                       │  - /dev device nodes
│  15.  devfs_register_vfs()               │  - Register devfs with VFS
│  16.  memfs_register_vfs()               │  - Register memfs with VFS
│  17.  Install IRQ handlers               │  - Timer (IRQ0) + Keyboard (IRQ1)
│  18.  timer_init()                       │  - Program PIT @ 100Hz (IRQ remains masked)
│  19.  display_front_page()               │  - VGA splash screen
│  20.  scheduler_bootstrap()               │  - Create tasks and prepare stacks
│  21.  pic_set_masks(0xFE, 0xFF)          │  - Unmask IRQ0 before scheduler_start()
└──────────────────────────────────────────┘
```

### Tasks Created in scheduler_bootstrap()

| Task | Priority | Mode | Purpose |
| ------ | ---------- | ------ | --------- |
| `idle` | 1 | Kernel | HLT loop, idle task |
| `blink` | 20 | Kernel* | Console blinker (user-mode execution not yet verified) |
| `writer` | 15 | Kernel* | Pong writer (user-mode execution not yet verified) |
| `counter` | 10 | User | Counter display |
| `debug` | 5 | Kernel | Serial debug heartbeat |
| `shell` | 30 | User | Interactive shell |

**Note:** Tasks marked `Kernel*` remain kernel-mode tasks. `make test` verifies only the embedded hello program's ring-3 path.

---

## 3. Interrupt & Exception Flow

```bash
┌─────────────────────────────────────────────────────────────────┐
│                    CPU Interrupt/Exception                      │
└─────────────────────┬───────────────────────────────────────────┘
                      │
          ┌───────────┴───────────────────────┐
          ▼                                   ▼
    Exception (0-31)                    Hardware IRQ (32-47)
          │                                   │
          ▼                                   ▼
    ISR Stub                               IRQ Stub
    (isr_stub_N)                        (isr_stub_32..47)
          │                                   │
          ▼                                   ▼
    isr_common                            irq_common
          │                                   │
          ▼                                   ▼
    exception_handler()         irq_breadcrumb() + handler()
          │                                   │
          ▼                                   ▼
    PANIC or                     ┌────────────┴────────────┐
    vmm_page_fault_handler       │                         │
    (num==14 → cr2)        timer_handler()         keyboard_handler()
                         (scheduler_tick())           (key_input)
                                 │                         ▼
                                 ▼                  signal_deliver()
                            task switch +            (if blocked)
                           signal_deliver()
                          
```

### IDT Gate Types

| Vector Range | Type | Purpose |
| ------------- | ------ | --------- |
| 0-7, 9-14, 16-31 | Interrupt Gate (0x8E) | CPU exceptions |
| 8 | Interrupt Gate + IST1 | Double Fault (dedicated IST stack) |
| 32-47 | Interrupt Gate (0x8E) | Hardware IRQs (PIC remapped to vectors 32-47) |
| 48-255 | Interrupt Gate (0x8E) | Reserved / spurious |

**IST1 (Interrupt Stack Table):** Double Fault (vector 8) uses IST1 to switch to a dedicated stack defined in the TSS, preventing triple faults when the current stack is corrupted.

### irq_common Stack Layout (16-byte aligned)

```bash
On entry (hardware IRQ):
  [RSP]           ← CPU pushed: SS, RSP, RFLAGS, CS, RIP (40 bytes)
  [RSP+40]        ← Stub pushed: error_code (0), vector (8 bytes)
  [RSP+48]        ← irq_common pushes: rax..r15 (120 bytes)
  Total: 176 bytes (176 % 16 = 0) ✓ 16-byte aligned for C call
```

### Timer IRQ Handler Flow

```bash
PIT IRQ0 (100Hz)
    │
    ▼
irq_common → timer_handler()
    │
    ├── Send EOI to PIC (0x20, 0x20)
    ├── ticks++ / seconds++
    ├── devfs_collect_timer_entropy()
    └── scheduler_tick(frame)
            │
            ├── Save current task context from irq_frame
            ├── cleanup_exiting_tasks()
            ├── wake_sleeping_tasks()
            ├── Age ready tasks (every 50 ticks)
            ├── task_pick_next() → highest priority READY
            ├── If preempt:
            │     ├── Switch page table if user mode
            │     ├── Update TSS.RSP0
            │     ├── Build new irq_frame on next task's stack
            │     └── signal_deliver() on task switch
            └── Return new RSP (or 0 for no switch)
```

---

## 4. Syscall Flow (SYSCALL/SYSRET)

```bash
User Mode                          Kernel Mode
┌─────────────────┐                ┌──────────────────────────┐
│                 │                │                          │
│  mov rax, num   │                │                          │
│  mov rdi, arg1  │                │                          │
│  mov rsi, arg2  │                │                          │
│  mov rdx, arg3  │                │                          │
│  mov r10, arg4  │                │                          │
│  mov r8,  arg5  │                │                          │
│  mov r9,  arg6  │                │                          │
│  syscall  ──────┼───────────────▶│ syscall_entry           │
│                 │                │ (kernel/syscall.asm)     │
│                 │                │ 1. Swap to kernel stack  │
│                 │                │ 2. Save user regs        │
│                 │                │ 3. Call syscall_handler()│
│                 │                │                 │        │
│                 │                │ syscall_handler()        │
│                 │                │ (kernel/syscall.c)       │
│                 │                │ switch(syscall_num)      │
│                 │                │   case SYS_WRITE: ...    │
│                 │                │   case SYS_FORK: ...     │
│                 │                │                          │
│                 │◀───────────────┤ 4. signal_deliver()     │
│  sysret         │                │ 5. Restore user regs     │
│                 │                │ 6. sysret to user        │
└─────────────────┘                └──────────────────────────┘
```

### Syscall Calling Convention

| Register | Purpose |
| ---------- | --------- |
| `rax` | Syscall number |
| `rdi` | arg1 / return value |
| `rsi` | arg2 |
| `rdx` | arg3 |
| `r10` | arg4 (syscall clobbers rcx) |
| `r8` | arg5 |
| `r9` | arg6 |

### Syscall Numbers

| Syscall | Number | Purpose |
| --------- | -------- | --------- |
| SYS_EXIT | 0 | Exit process |
| SYS_WRITE | 1 | Write to fd |
| SYS_READ | 2 | Read from fd |
| SYS_GETPID | 3 | Get process ID |
| SYS_YIELD | 4 | Yield CPU |
| SYS_OPEN | 5 | Open file |
| SYS_CLOSE | 6 | Close fd |
| SYS_STAT | 7 | Get file stat |
| SYS_UNLINK | 8 | Remove file |
| SYS_EXEC | 9 | Execute program |
| SYS_EXEC_WITH_ARGS | 10 | Execute with argc/argv |
| SYS_FORK | 11 | Create process (CoW) |
| SYS_WAIT | 12 | Wait for child |
| SYS_KILL | 13 | Send signal |
| SYS_SIGNAL | 14 | Register signal handler |
| SYS_PIPE | 15 | Create pipe |
| SYS_MMAP | 16 | Map memory |
| SYS_MUNMAP | 17 | Unmap memory |
| SYS_SETSID | 18 | Create session |
| SYS_SETPGID | 19 | Set process group |
| SYS_GETPGID | 20 | Get process group |
| SYS_TCGETPGRP | 21 | Get process group |
| SYS_TCSETPGRP | 22 | Set process group |
| SYS_MPROTECT | 23 | Memory protection |
| SYS_DLOPEN | 24 | Dynamic load |
| SYS_DLSYM | 25 | Dynamic symbol |
| SYS_DLCLOSE | 26 | Dynamic close |
| SYS_CAP_CREATE | 27 | Create capability |
| SYS_CAP_GRANT | 28 | Grant capability |
| SYS_CAP_REVOKE | 29 | Revoke capability |
| SYS_IPC_SEND | 30 | IPC send |
| SYS_IPC_RECV | 31 | IPC receive |
| SYS_IPC_CALL | 32 | IPC call |
| SYS_IPC_NOTIFY | 33 | IPC notify |

**Note:** `getenv`/`setenv` are shell builtins (not syscalls). Environment variables are handled via IPC.

- `IA32_LSTAR` = `syscall_entry`
- `IA32_STAR` = kernel_CS:user_CS (0x08:0x1B)
- `IA32_FMASK` = 0x200 (clear IF on entry)
- `IA32_EFER.SCE` = 1 (enable SYSCALL/SYSRET)

### User Mode Transition

- `task_set_usermode()` creates a per-task page table, sets up user stack, and configures `context.rsp`
- `scheduler_start()` builds an iretq frame (SS, RSP, RFLAGS, CS, RIP) and switches to user mode
- `tss_init()` sets up TSS with RSP0 for kernel stack on ring3→ring0 transitions

---

## 5. Scheduler & Task Switching

```bash
┌─────────────────────────────────────────────────────────────────┐
│                    scheduler_tick() (100Hz)                     │
└──────────────────────┬──────────────────────────────────────────┘
                       │
         ┌─────────────┼─────────────┐
         ▼             ▼             ▼
   Save Context    Wake Sleeping  Priority Aging
   (from irq_      Tasks (every   (every 50 ticks
    frame)          tick)          ~0.5s)
         │             │             │
         └─────────────┼─────────────┘
                       ▼
               task_pick_next()
               (Highest priority,
                round-robin fairness)
                       │
         ┌─────────────┼─────────────┐
         ▼             ▼             ▼
   Same Task?     Switch Tasks   signal_deliver()
   (return 0)     (build irq_    (check pending
                   frame)         signals)
                       │
                       ▼
               Return new RSP
               (or 0 for no switch)
```

### Task States

```bash
                  ┌──────────────┐
                  │   READY      │  task_create()
                  └──────┬───────┘
                         │ scheduler picks
                         ▼
                  ┌──────────────┐     time slice /
                  │   RUNNING    │──────────────────┐
                  └──────┬───────┘   preempt /      │
                         │      block               │
              ┌──────────┼──────────┐               │
              ▼          ▼          ▼               │
        ┌─────────┐ ┌──────────┐ ┌──────────┐       │
        │ BLOCKED │ │ EXITING  │            │       │
        └────┬────┘ └────┬─────┘            │       │
             │           │                  │       │
             │ wakeup    │ timeout          │       │
             └───────────┴──────────────────┘       │
                   │                                │
                   └──── task_unblock() ────────────┘
                        (reaper cleans EXITING)
```

**Note:** Sleeping tasks are represented via `TASK_BLOCKED` with a `wake_tick` deadline.

### Context Switch (Preemptive)

1. Timer IRQ → `scheduler_tick(frame)`
2. Save all GPRs from `irq_frame_t*` to `current_task->context`
3. `task_pick_next()` → highest priority READY task
4. If different task:
   - Switch page table if user mode (`vmm_switch_page_table`)
   - Update TSS.RSP0 for new task's kernel stack
   - Build new `irq_frame_t` on new task's stack (with correct CS/SS for privilege change)
   - signal_deliver() checks pending signals
   - Return new RSP → `irq_common` restores regs + `iretq`

### Scheduling Policy

- **Priority-based** (0-255, higher = more important)
- **Round-robin fairness** within same priority level
- **Priority aging**: Ready tasks gain +1 priority every 50 ticks (~0.5s), capped at 255
- **Time slice**: 50ms per task; slice expiry triggers preemptive switch to equal-priority task
- **Preemption** occurs when:
  - A higher-priority READY task exists
  - Time slice expired and same-priority task available
  - Current task is BLOCKED/EXITING

### Process Groups & Sessions

Each task has process group/session metadata for job control:

- `pgid` — Process Group ID
- `sid` — Session ID
- `tty_fd` — Controlling terminal fd
- `process_group_next` / `session_next` — Link lists

### Capability Table

Each task has a `cap_table_t` (up to 128 capability slots) for capability-based IPC security:

- Each capability has `obj_id`, `rights` (bitmask), `gen` (anti-forgery counter)
- Object types: endpoint, memory, interrupt, port, device, thread, process

---

## 6. Memory Management

### Physical Memory (Page Frame Allocator)

```bash
Bitmap Allocator (kernel/paging.c)
├── 256MB physical memory → 65536 frames (4KB each)
├── Bitmap: 8192 bytes (1 bit per frame)
├── alloc_frame() → first-fit scan
└── free_frame()  → clear bit
```

### Kernel Heap

```bash
First-Fit Allocator (kernel/heap.c)
├── 4MB at 0xFFFF800001000000
├── Header: size, magic, free flag
├── Coalescing on free()
└── Used for: task structs, page tables, kmalloc()
```

### Virtual Memory Manager (VMM)

```bash
Per-Task Page Tables (kernel/vmm.c)
├── vmm_create_page_table()  → new PML4 + copy kernel mappings (upper half)
├── vmm_map_page()              → 4-level walk, allocate intermediate tables
├── vmm_page_fault_handler() → Demand paging + stack growth + SIGSEGV/SIGBUS
├── vmm_clone_page_table()   → fork() CoW (copy user half, share kernel half)
├── vmm_setup_user_stack()        → Set up user stack with guard page
└── vmm_switch_page_table()  → load CR3
```

### Page Fault → Signal Delivery

User-mode page faults no longer panic. Instead:

```bash
vmm_page_fault_handler(err_code, cr2)
    │
    ├── Address in guard page (stack overflow):
    │     → signal_deliver_sigsegv() → SIGSEGV
    │
    ├── Address between guard and stack top:
    │     → Allocate page, map at address
    │     → Move guard page down 1 page
    │     → Update task->user_stack_base
    │     → Max 8MB total stack size
    │
    ├── Invalid access (no mapping):
    │     → signal_deliver_sigsegv() → SIGSEGV
    │
    └── Other faults:
          → SIGBUS
```

### Block Cache Layer

```bash
Block Cache (kernel/block_cache.c)
├── 64-entry LRU cache
├── Writeback support (sync, invalidate)
├── Per-entry: sector count, dirty flag, LRU list
└── Used by Btrfs read/write paths and block device layer
```

### BLAKE2B Crypto

```bash
Crypto (kernel/crypto.c)
├── BLAKE2B-256 implementation
├── Superblock checksum verification
├── Node checksum verification (B-tree integrity)
└── Feeds /dev/random entropy pool
```

### Stack Growth (Auto)

```bash
User stack fault at address X:
  if X in guard page (user_stack_base):
      → SIGSEGV (stack overflow)
  else if X between guard and stack top:
      → Allocate page, map at X
      → Move guard page down 1 page
      → Update task->user_stack_base
      → Max 8MB total stack size
```

---

## 7. Filesystem Architecture

```bash
┌─────────────────────────────────────────────────────────────────┐
│                            VFS Layer                            │
│  (kernel/fs/vfs.c)                                              │
│  open, close, read, write, stat, mkdir, rmdir, unlink, readdir  │
└─────────────────────────┬───────────────────────────────────────┘
                          │
        ┌─────────────────┼─────────────────┐
        ▼                 ▼                 ▼
   ┌─────────┐      ┌───────────┐     ┌──────────┐
   │ MemFS   │      │   Btrfs   │     │  DevFS   │
   │ (RAM)   │      │ (Read-Only│     │ /dev/    │
   │ /mem/   │      │ +Phase1 W)│     │ null,    │
   └─────────┘      └───────────┘     │ zero,    │
                                      │ random,  │
                                      │ urandom, │
                                      │ tty0-3,  │
                                      │ fb       │
                                      └──────────┘
```

### Virtual Filesystem (VFS)

- **Mount Points** — Multiple filesystem support
- **Operations** — open, close, read, write, stat, readdir, unlink, mkdir, rmdir
- **MemFS Overlay** — Writable in-memory filesystem under `/mem`

### Btrfs Read Path

```bash
btrfs_read()
    │
    ▼
btrfs_tree_search_ge()  ──▶ btrfs_load_node() (block cache)
    │                           (4KB node via block cache read)
    ▼
Walk B-tree to leaf
    │
    ▼
Find EXTENT_DATA items
    │
    ▼
For each extent:
  - Inline: copy from leaf
  - Regular: read disk sectors (block cache)
```

### Btrfs Phase 1 Write Support (In-Memory CoW)

```bash
btrfs_write()
    │
    ▼
Track extent in memory (extent_tracks[])
    │
    ▼
Allocate heap buffer for data
    │
    ▼
Update open file position/size
    │
    ▼
Mark inode dirty (future: persist to disk)

btrfs_mkdir() / btrfs_rmdir() / btrfs_unlink()
    │
    ▼
Track in memory (dirty node tracking for CoW leaf modifications)

btrfs_sync()  — placeholder for future disk persistence
```

### Btrfs Features

- **Superblock** — Parsing and validation with BLAKE2B checksum
- **B-tree Navigation** — Tree search, lower-bound, leaf iteration
- **Node Cache** — 8-entry LRU cache
- **Structural Validation** — Bounds checking for leaf items
- **Multi-extent spanning reads** — Files spanning multiple extents
- **Hole handling** — Sparse file zero-fill

---

## 8. Signal & IPC Architecture

### Signals (20+ signal types)

```bash
signal_send(pid, sig)
    │
    ▼
task->pending_signals |= (1 << sig)
    │
    ▼
If task BLOCKED → make READY
    │
    ▼
signal_deliver()  (called from scheduler_tick() and syscall return)
    │
    ▼
For each pending signal:
  - Default handler → exit (SIGTERM, SIGSEGV, etc.)
  - SIG_IGN → skip
  - User handler → call it (on user stack via signal trampoline)
```

Signal delivery occurs at two points:

1. `scheduler_tick()` — after task switch, before returning to user mode
2. `syscall return` — before `sysret` to user mode

### Pipes

```bash
pipe() → pipe_create()
    │
    ▼
Returns (read_fd, write_fd)
    │
    ▼
pipe_read()  ──▶ ring buffer (4KB) ──▶ pipe_write()
    │                                    │
    │         readers/writers count      │
    │         (EOF when writers=0)       │
    ▼                                    ▼
Blocking on empty/full via task_block_current()
```

### IPC (Message Queues)

```bash
ipc_send_msg() / ipc_recv_msg() / ipc_call() / ipc_notify()
    │
    ▼
Capability-based IPC (kernel/ipc.c)
├── Endpoint objects with send/recv queues
├── Blocking and non-blocking modes
├── Synchronous call (CALL) / reply
├── Capability transfer in messages
└── Up to 120 bytes inline data + 2 transferred capabilities per message
```

### Synchronization Primitives

```bash
Spinlocks (kernel/sync.c)
├── spinlock_init/lock/unlock/try_lock
└── Simple non-reentrant mutual exclusion

Mutexes
├── mutex_init/lock/try_lock/unlock
├── Owner tracking + wait queues
└── Blocking on contention

Semaphores
├── semaphore_init/wait/try_wait/signal
├── Counting semaphores with blocking wait queue
└── Decrements on wait, increments on signal
```

---

## 9. Device Driver Model

### Block Devices

```bash
┌────────────────────────────────────────────────────┐
│ block.c (layer)                                    │
│ block_register(name, ops, sector_size)             │
│ block_read/write(device, lba, count, buffer)       │
└────────────────────┬───────────────────────────────┘
                     │
          ┌──────────┴──────────┐
          ▼                     ▼
    ata.c (ATA PIO/DMA)    block_cache.c (64-entry LRU)
    ├─ ata_read_sectors()   ├─ LRU cache with writeback
    ├─ ata_write_sectors()  ├─ sync, invalidate, stats
    ├─ ata_dma_init()       └───────────────────────────
    ├─ ata_register_block_dev()
    ├─ PCI discovery (IDE controller class 0x01/0x01)
    ├─ BMIDE base from BAR4, PRD table allocation
    ├─ LBA28 and LBA48 DMA read/write with PIO fallback
    └─ LBA48 support for disks > 128GB
```

### Character Devices

```bash
┌──────────────────────────────────────────────────┐
│ devfs.c (devfs layer)                            │
│ devfs_register(name, type, minor)                │
│ devfs_read/write(path, buffer, size)             │
└────────────────────────┬─────────────────────────┘
                         │
            ┌────────────┴───────────┐
            ▼                        ▼
    ┌───────────────────┐  ┌───────────────────┐
    │ Character Devices │  │ Entropy Sources   │
    │ /dev/null         │  │ Timer jitter      │
    │ /dev/zero         │  │ Keyboard scancodes│
    │ /dev/random       │  │ Mouse events      │
    │ /dev/urandom      │  └───────────────────┘
    │ /dev/tty0-3       │
    │ /dev/fb           │
    └───────────────────┘
```

### /dev/random & /dev/urandom

- **Entropy pool**: 256 bytes with BLAKE2B mixing
- **Entropy estimation** (bits tracked)
- `/dev/random` — Blocking when entropy < 8 bits
- `/dev/urandom` — Non-blocking PRNG (LFSR seeded from entropy pool)
- **Entropy collection**: `devfs_collect_timer_entropy()`, `devfs_collect_keyboard_entropy()`, `devfs_collect_mouse_entropy()`

### /dev/tty0-3 (Virtual Terminals)

- Four VTs with switching via `devfs_tty_switch(n)` / `devfs_tty_get_active()`
- Only active TTY receives keyboard input / console output

### Framebuffer

```bash
┌───────────────────────────────────────────────┐
│ framebuffer.c / console.c                     │
│ VGA text mode 80x25                           │
│ Formatted output with 9 format specifiers     │
│ Front page display with NovaT branding        │
└───────────────────────────────────────────────┘
```

### PCI Enumeration

```bash
pci.c — PCI bus enumeration
├── Discover devices by class/subclass
├── IDE controller (class 0x01, subclass 0x01)
├── NVMe controller (class 0x01, subclass 0x08)
├── USB xHCI controller (class 0x0C, subclass 0x30)
├── Display controller (class 0x03, subclass 0x00)
├── Multimedia Audio (class 0x04, subclass 0x03)
├── Read BARs for memory-mapped I/O
├── Enable bus mastering
└── ACPI _PRT for interrupt routing
```

### Modern Hardware Drivers (Architecture)

```bash
ACPI (Prerequisite)
├── RSDP discovery (EBDA scan)
├── XSDT/RSDT/SSDT parsing
├── FADT (power management)
├── MADT (APIC configuration)
├── PCIe enumeration via _BBN
└── Interrupt routing via _PRT
    │
    ├── NVMe (Block Device)
    │   ├── pci_find_device(0x01, 0x08)
    │   ├── BAR mapping via vmm_map_page()
    │   ├── Admin + I/O queues (MSI-X)
    │   ├── nvme_read/write/trim()
    │   └── block_register("nvme0", &nvme_ops, 512)
    │
    ├── XHCI (USB 3.x)
    │   ├── pci_find_device(0x0C, 0x30)
    │   ├── Capability registers
    │   ├── TRB rings (Command/Event/Transfer)
    │   ├── HID + Mass Storage
    │   └── Char device registration
    │
    ├── i915 (GPU — Future)
    │   ├── pci_find_device(0x03, 0x00)
    │   ├── Mode setting + linear framebuffer
    │   └── KMS (Connector/Encoder/CRTC)
    │
    └── HDA (Audio — Future)
        ├── pci_find_device(0x04, 0x03)
        ├── Controller + codec initialization
        └── Stream management (playback/capture)
```

---

## 10. Key Data Structures

### Task States s

```c
typedef enum {
    TASK_READY = 0,
    TASK_RUNNING = 1,
    TASK_BLOCKED = 2,
    TASK_EXITING = 3
} task_state_t;
```

### Task Control Block (`kernel/task.h`)

```c
typedef struct task {
    uint32_t pid;              /* Process ID */
    char name[32];             /* Task name */
    task_state_t state;        /* READY, RUNNING, BLOCKED, EXITING */
    uint8_t priority;           /* 0-255 (higher = more important) */
    uint32_t time_slice;        /* ms */
    uint32_t time_used;         /* ticks */
    uint8_t ring;               /* 0=kernel, 3=user */
    uint64_t wake_tick;         /* Wake deadline for blocked tasks */
    void* wait_obj;             /* Blocking object */
    struct task* wait_next;     /* Next in wait queue */
    struct task* parent;        /* Parent task */
    struct task* first_child;   /* First child */
    struct task* sibling_next;  /* Next sibling */
    struct task* next;          /* Ready queue linked list */
    int exit_code;              /* Exit status */
    uint64_t user_stack_top;    /* User stack top */
    uint64_t user_stack_base;   /* User stack base (guard page) */
    uint32_t pgid;              /* Process Group ID */
    uint32_t sid;               /* Session ID */
    int tty_fd;                 /* Controlling terminal fd */
    struct task* process_group_next;
    struct task* session_next;
    cap_table_t* cap_table;     /* Capability table */
    context_t context;          /* CPU register state */
    uint8_t* stack;             /* Kernel stack */
    uint32_t stack_size;        /* Stack size (8KB) */
    void* page_table;           /* VMM page_table_t* */
    uint32_t pending_signals;  /* Bitmask */
    void* signal_handlers[32]; /* Signal handlers */
} task_t;
```

### Interrupt Frame (`kernel/task.h`)

```c
typedef struct irq_frame {
    uint64_t rax, rbx, rcx, rdx, rsi, rdi, rbp;
    uint64_t r8, r9, r10, r11, r12, r13, r14, r15;
    uint64_t int_no, err_code;
    uint64_t rip, cs, rflags;
    uint64_t rsp, ss;         /* For privilege-change iretq */
} irq_frame_t;
```

### CPU Context (`kernel/task.h`)

```c
typedef struct {
    uint64_t r15, r14, r13, r12, r11, r10, r9, r8;
    uint64_t rdi, rsi, rdx, rcx, rbx, rax;
    uint64_t rbp, rsp, rip, rflags;
} context_t;
```

### Capability Table (`kernel/capability.h`)

```c
typedef struct {
    uint64_t obj_id;        /* Kernel object ID */
    uint32_t rights;         /* Allowed operations (bitmask) */
    uint32_t gen;            /* Generation counter (anti-forgery) */
    uint64_t reserved;
} capability_t;

typedef struct {
    capability_t cap;
    int valid;
    uint32_t obj_type;
} cap_slot_t;

typedef struct {
    cap_slot_t slots[MAX_CAPABILITIES]; /* 128 slots */
    uint32_t count;
    uint32_t next_free;
} cap_table_t;
```

### Page Table (`kernel/vmm.h`)

```c
typedef struct {
    uint64_t* pml4;  /* Kernel virtual address of PML4 */
} page_table_t;
```

### Synchronization Primitives (`kernel/sync.h`)

```c
typedef struct { volatile uint8_t locked; } spinlock_t;

typedef struct {
    spinlock_t lock;
    task_t* owner;
    task_t* wait_head;
    task_t* wait_tail;
} mutex_t;

typedef struct {
    volatile int32_t count;
    spinlock_t lock;
    task_t* wait_head;
    task_t* wait_tail;
} semaphore_t;
```

---

## 11. Build System

### Makefile Variables

| Variable | Default | Effect |
| ---------- | --------- | -------- |
| `DEBUG=1` | 0 | `-Og -g` instead of `-O2` |
| `MINIMAL=1` | 0 | Minimal kernel (no FS, no user mode) |
| `VMM_DEBUG=1` | 0 | Enable VMM debug prints |
| `USERMODE_TEST=1` | 0 | Boot embedded hello in ring 3 (used by `make test`) |
| `EXTRA_MINIMAL_SOURCES` | "" | Extra C files for minimal build |

### Targets

```bash
make              # Build kernel + os.img
make user_progs   # Build user programs (user_prog/ directory)
make test         # Clean build + ring-3 hello/syscall/exit + shell assertions
make run          # QEMU framebuffer
make run-serial   # QEMU + serial log
make debug        # QEMU paused for GDB (port 1234)
make smoke-test   # Clean build + bounded QEMU run reaching [shell] ready within 60s
```

### Embedded Hello ELF Flow

The `hello` user program is compiled separately and embedded into the kernel image at build time:

| Step | Description |
| ------ | ------------- |
| 1. | `make -C user_prog hello` — Compiles `user_prog/hello.c` → `user_prog/build/hello` |
| 2. | `ld -r -b binary` — Embeds ELF binary into `build/hello_embed.o` |
| 3. | `ld -r` — Links embedded object into `build/kernel.elf` |
| 4. | `make test` sets `USERMODE_TEST=1` and starts hello in ring 3 via `iretq` |
| 5. | `sys_write(1, msg, sizeof(msg) - 1)` prints `Hello from user mode!` via serial |
| 6. | `sys_exit(0)` yields to the shell task |

**Note:** `make smoke-test` uses the normal kernel-mode shell path. `make test` separately verifies ring-3 entry, the complete `sys_write` output, task exit, and shell readiness in QEMU.

### Cross-Compiler

- Path: `/home/user/gcc-15.2.0-nolibc/x86_64-linux`
- Used for: kernel + user programs
- Target: `x86_64-linux` (no libc)

### Key Source Files

```bash
kernel/
├── arch/x86_64/kernel_entry.asm  64-bit entry point
├── arch/x86_64/gdt.c/.h/.asm     Global Descriptor Table
├── arch/x86_64/idt.c/.h/.asm     Interrupt Descriptor Table
├── arch/x86_64/pic.c/.h          PIC remap + interrupt control
├── arch/x86_64/tss.c/.h          Task State Segment
├── arch/x86_64/syscall.c/.h/.asm System call interface
├── boot/boot_contract.h          Bootloader-kernel contract
├── init/kernel.c                 Main kernel init (kmain_init)
├── init/panic.c                  Kernel panic handler
├── mm/paging.c/.h                Page frame allocator
├── mm/heap.c/.h                  Kernel heap allocator
├── mm/vmm.c/.h                   Virtual memory manager
├── mm/cow.c/.h                   Copy-on-write
├── task/task.c/.h                Task management + scheduler
├── task/signal.c/.h              Signal framework
├── task/sync.c/.h                Synchronization primitives
├── task/ipc.c/.h                 Message queues / IPC
├── task/pipe.c/.h                Pipe IPC
├── ipc/capability.c/.h           Capability table (merged from task/)
├── ipc/message.c/.h              IPC message structures
├── ipc/endpoint.c/.h             Endpoint objects
├── ipc/portal.c/.h               Portal IPC
├── fs/vfs.c/.h                   Virtual filesystem
├── fs/devfs.c/.h                 Device filesystem
├── fs/btrfs/btrfs.c/.h           Btrfs filesystem
├── fs/btrfs/btrfs_tree.c/.h      B-tree navigation
├── fs/btrfs/btrfs_trans.c/.h     Btrfs transactions
├── drivers/pci.c/.h              PCI enumeration
├── drivers/acpi.c/.h             ACPI table parser
├── drivers/nvme.c/.h             NVMe PCIe controller (block device)
├── drivers/xhci.c/.h             USB 3.x xHCI controller (future)
├── drivers/ata.c/.h              ATA PIO/DMA driver
├── drivers/block.c/.h            Block device layer
├── drivers/block_cache.c/.h      64-entry LRU block cache
├── drivers/console.c/.h          VGA text mode
├── drivers/framebuffer.c/.h      Framebuffer driver
├── drivers/keyboard.c/.h         PS/2 keyboard driver
├── drivers/serial.c/.h           COM1 serial port
├── drivers/timer.c/.h            PIT timer driver
├── drivers/i915.c/.h             Intel GPU modesetting (future)
├── drivers/hda.c/.h              Intel HD Audio (future)
├── exec/elf.c/.h                 ELF loader
├── exec/usermode.c/.h            User mode transitions
├── lib/crypto.c/.h               BLAKE2B implementation
├── lib/debug.c/.h                Debug logging
├── lib/panic.c/.h                Error handling
├── lib/string.c/.h               String utilities
├── lib/libc.c/.h                 Minimal kernel-side libc shim
├── shell/shell.c/.h              Interactive shell
├── shell/minimal_shell.c         Minimal shell
├── debug/kgdb.c/.h                 GDB stub (DEBUG=1 only)
├── debug/kdump.c/.h                Crash dump (DEBUG=1 only)
├── include/                        Public headers mirroring source layout
└── linker.ld                     Kernel linker script (linked at 1MiB)

user_prog/
├── libc/libc.c/.h              User-space libc (distinct from kernel/lib/libc.c)
├── hello.c                     Example user program (embedded into kernel image)
├── fibonacci.c                 Example user program
├── test.c                      Example user program
└── ...                         More user programs
```

---

## 12. Debugging

### GDB (via `make debug`)

```bash
# Terminal 1
make debug
# QEMU starts paused on port 1234

# Terminal 2
gdb build/kernel.elf
(gdb) target remote :1234
(gdb) break scheduler_start
(gdb) continue
```

### Serial Logging

- `make run-serial` → output to `build/log/serial.log`
- COM1 (0x3F8) used for breadcrumbs and debug prints
- Breadcrumbs: single-byte outputs (`'I'`, `'H'`, `'S'`, `'K'`, `'W'`, `'0'`, etc.)

### Debug Features

- **COM1 breadcrumbs** — Single-byte outputs at critical boot stages
- **Register dumps** — RSP, RBP, CR3, RIP on exception and scheduler start
- **Kernel backtrace** — Frame-pointer chain walk on scheduler start
- **Debug level** — `debug_set_level(LOG_DEBUG)` controlled via `__debug_sti_continue` flag from GDB

### QEMU Debug Flags

```bash
qemu-system-x86_64 -d int,cpu_reset -no-reboot ...
```

### .gdbinit

Pre-configured: `gdb build/kernel.elf` auto-connects, sets breakpoints at `scheduler_start` and `scheduler_bootstrap`.

---

## 13. Known Limitations

See **docs/STATUS_MATRIX.md** — section "Limitations" — for the authoritative list of limitations. That document is the single source of truth for known limitations; updates to status must be made there and this section will not be duplicated.

---

## 14. Revision History

| Date | Changes |
| ---------- | ------- |
| 2026-11-09 | Added Source Tree Map section (section 0) documenting cleaned kernel layout: kgdb/kdump moved to kernel/debug/, capability merged into kernel/ipc/, boot_contract.h in kernel/boot/, include/ mirror documented |
| 2026-09-04 | **Major update**: Timer IRQ fixed and scheduler enabled; added IST1 for double fault; updated all architecture diagrams to reflect working preemptive multitasking; added capability tables, process groups/sessions, block cache, BLAKE2B crypto, /dev/random+urandom, /dev/tty0-3, Phase 1 Btrfs writes, page fault→signal delivery, synchronization primitives |
| 2026-09-02 | Initial architecture documentation |
