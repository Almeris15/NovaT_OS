# NovaT_OS Architecture Documentation

**Last Updated:** November 15, 2026

---

## Table of Contents

| # | Section | Description |
| --- | --------- | ------------- |
| 0 | [Source Tree Map](#0-source-tree-map) | Kernel directory layout and source file locations |
| 1 | [Memory Layout](#1-memory-layout) | Virtual address space, page tables, kernel/user split |
| 2 | [Boot Flow](#2-boot-flow) | BIOS → Bootloader → Kernel init sequence |
| 3 | [Interrupt & Exception Flow](#3-interrupt--exception-flow) | IDT gates, IRQ routing, timer/keyboard handlers |
| 4 | [Syscall Flow](#4-syscall-flow-syscalliretq) | SYSCALL entry, syscall ABI, IRETQ return |
| 5 | [Scheduler & Task Switching](#5-scheduler--task-switching) | Timer scheduling and context switch |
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
│   │   ├── syscall.c/.h/.asm # SYSCALL entry and IRETQ return path
│   │   └── kernel_entry.asm  # 64-bit kernel entry point
│   ├── boot/
│   │   └── boot_contract.h   # Bootloader-kernel contract (memory map, symbols)
│   ├── init/                 # Kernel entry and boot sequence
│   │   └── kernel.c          # kmain_init(), scheduler_bootstrap()
│   ├── mm/                   # Memory management
│   │   ├── paging.c          # Page frame allocator
│   │   ├── heap.c            # Kernel heap allocator
│   │   ├── vmm.c             # Virtual memory manager (paging, faults)
│   │   └── cow.c/.h          # Copy-on-write fork support
│   ├── task/                 # Task management and scheduler
│   │   ├── task.c            # Task creation, scheduler_tick(), context switch
│   │   ├── signal.c/.h       # Signal delivery and handling
│   │   ├── sync.c/.h         # Spinlocks, mutexes, semaphores
│   │   ├── ipc.c/.h          # Message queues / IPC
│   │   └── pipe.c/.h         # Pipe IPC
│   ├── ipc/                  # Capability-based IPC
│   │   ├── capability.c      # Capability operations
│   │   ├── message.c/.h      # IPC message structures
│   │   ├── endpoint.c/.h     # Endpoint objects (send/recv queues)
│   │   └── portal.c/.h       # Portal IPC
│   ├── fs/                   # Filesystems
│   │   ├── vfs.c             # Virtual filesystem layer
│   │   ├── devfs.c           # Device filesystem (/dev)
│   │   └── btrfs/            # Btrfs filesystem
│   │       ├── btrfs.c/.h    # Btrfs superblock, inode lookup
│   │       ├── btrfs_tree.c/.h # B-tree navigation
│   │       └── btrfs_trans.c/.h # Transaction layer (WAL + extent allocation)
│   ├── drivers/              # Driver implementations (.c)
│   ├── exec/                 # ELF loader and user mode
│   │   ├── elf.c             # ELF64 loader
│   │   └── usermode.c/.h     # User-mode transitions (iretq frame setup)
│   ├── lib/                  # Kernel-side libraries
│   │   ├── string.c          # String utilities
│   │   ├── libc.c            # Minimal kernel-side libc shim
│   │   ├── panic.c           # Kernel panic implementation
│   │   ├── crypto.c          # BLAKE2B
│   │   └── debug.c           # Debug logging
│   ├── shell/                # Interactive shell
│   │   ├── shell.c/.h        # Shell command loop
│   │   └── minimal_shell.c   # Minimal shell (MINIMAL builds)
│   ├── debug/                # Kernel debugging (included in the default build)
│   │   ├── kgdb.c            # GDB remote serial protocol stub
│   │   └── kdump.c           # Kernel crash dump infrastructure
│   ├── include/              # Public headers
│   │   ├── arch/x86_64/
│   │   ├── capability/
│   │   ├── drivers/
│   │   ├── exec/
│   │   ├── fs/
│   │   ├── mm/
│   │   └── task/
│   └── linker.ld             # Kernel linker script (linked at 1MiB)
├── user_prog/                # User programs (built separately)
│   ├── libc/                 # User-space libc (distinct from kernel/lib/libc.c)
│   │   ├── libc.c            # Experimental user-space libc and syscall wrappers
│   │   └── libc.h            # User-space libc header
│   ├── hello.c               # Example user program (embedded into kernel image)
│   ├── fibonacci.c           # Example user program
│   ├── test.c                # Example user program
│   └── ... (more user programs)
├── bootloader/
│   ├── boot.asm              # BIOS bootloader (MBR + stage 2)
│   ├── uefi_loader.c         # UEFI image/loader support
│   └── uefi/
│       ├── bootx64.c         # UEFI application
│       └── Makefile          # UEFI application build
├── Makefile                  # Root kernel build
├── toolchain.mk              # Toolchain auto-detection and flags
├── Dockerfile                # Build environment (ubuntu:26.04)
└── AGENTS.md                 # Agent instructions
```

### Key Layout Decisions

| Area | Location | Notes |
| ------ | ---------- | ------- |
| Capability/IPC | `kernel/ipc/` and `kernel/task/` | Capability objects and message IPC are separate from task pipes |
| Debug support | `kernel/debug/` | KGDB and kdump are compiled by default; KGDB initializes at scheduler bootstrap, kdump does not |
| Boot contract | `kernel/boot/boot_contract.h` | Shared bootloader↔kernel contract |
| Kernel libc | `kernel/lib/libc.c` | Minimal shim; user programs use `user_prog/libc/libc.c` |
| User programs | `user_prog/` | Built separately; not packaged into OS image |

### Include Path Convention

Public headers are primarily in `kernel/include/`; some private headers remain
beside their implementation files:

- Source: `kernel/mm/vmm.c` → Header: `kernel/include/mm/vmm.h`
- Source: `kernel/fs/btrfs/btrfs_trans.c` → Header: `kernel/fs/btrfs/btrfs_trans.h`
- Source: `kernel/ipc/capability.c` → Header: `kernel/include/capability/capability.h`

The Makefile adds `-I` flags for the public header directories and source
subdirectories to support both `<mm/vmm.h>` and subsystem-local includes.
The root build compiles `kernel/ipc/capability.c`, but does not include the separate
`endpoint.c`, `message.c`, or `portal.c` implementations in its default source list.

---

## 1. Memory Layout

```bash
┌─────────────────────────────────────────────────────────────┐
│ 0xFFFFFFFFFFFFFFFF                                          │
│                    Kernel Space (Shared)                    │
│ 0xFFFF800000000000 ── KERNEL_BASE (higher-half direct map)  │
├─────────────────────────────────────────────────────────────┤
│                                                             │
│                    Unmapped / Reserved Region               │
│                                                             │
├─────────────────────────────────────────────────────────────┤
│ 0x0000800000000000 ── USER_SPACE_LIMIT                      │
│                    User Space (Per-Task)                    │
│  ┌─────────────────────────────────────────────────────┐    │
│  │ User Stack (embedded test grows down on faults)     │    │
│  │  ─────────────────────────────────────────────────  │    │
│  │ Intended stack guard (not fully verified)           │    │
│  │  ─────────────────────────────────────────────────  │    │
│  │ Other user addresses (no VMA policy)               │    │
│  │  ─────────────────────────────────────────────────  │    │
│  │ BSS / Data / Text (ELF segments)                    │    │
│  └─────────────────────────────────────────────────────┘    │
│ 0x0000000000400000 ── Embedded hello load address           │
└─────────────────────────────────────────────────────────────┘
```

### Key Addresses

| Address / setting | Value | Description |
| -------- | ------- | ------------- |
| `KERNEL_BASE` | `0xFFFF800000000000` | Higher-half kernel mapping base |
| Embedded hello stack top | `0x0000007FFFFFF000` | Initial stack pointer used by `scheduler_bootstrap()` |
| User stack growth limit | `8 MiB` | Limit enforced by the page-fault handler for the configured stack |
| Lower-half user limit | `0x0000800000000000` | Boundary checked by the VMM page-fault handler |
| `USER_PROGRAM_BASE` | `0x400000` | ELF load address |
| `PHYS_MEMORY_START` | `0x100000` | Allocator lower bound; reserved ranges are excluded from usable frames |
| `PHYS_MEMORY_END` | `0x100000000` | Allocator upper bound (4 GiB); usable frames depend on the boot memory map |
| `HEAP_VADDR` | `0xFFFF800001000000` | Kernel heap base; allocator arena is 4 MiB, but boot currently maps 256 KiB |

### Page Table Structure (4-Level Paging)

```bash
PML4 (512 entries) → PDPT (512 entries) → PD (512 entries) → PT (512 entries) → 4KB Page
     [511]                [511]              [511]             [511]
   Kernel Space       Kernel Space       Kernel Space      Kernel Space
   (256-511)          (256-511)          (256-511)         (256-511)

   User Space         User Space         User Space        User Space
   (0-255)            (0-255)            (0-255)           (0-255)
```

Task page tables copy the bootloader's lower-half identity mappings into private
page-table pages and share the supervisor-only upper-half kernel mappings. Lower-half
addresses are not automatically user-accessible: user ELF pages must carry
`PTE_USER` at each level, and the embedded hello loader splits the relevant 2 MiB
huge page before mapping its 4 KiB user pages.

IST1 (Interrupt Stack Table) is used for the Double Fault handler (vector 8) to prevent triple faults on corrupted stacks.

---

## 2. Boot Flow

The BIOS and UEFI loaders are separate entry paths. The sequence below describes
the shared kernel initialization after control reaches `kmain_init()`.

```bash
┌─────────────┐
│    BIOS     │
│   / QEMU    │
└──────┬──────┘
       │
       ▼
┌──────────────────┐
│  BIOS bootloader │  (bootloader/boot.asm)
│  - Stage 1 (MBR) │  - Real mode, loads stage 2
│  - Stage 2       │  - Protected mode, LBA reads
│    - A20 enable  │  - Long mode, paging setup
│    - GDT load    │  - Copies kernel to 1MiB
│    - Paging      │  - Jumps to kernel_entry
└────────┬─────────┘
         │
         ▼
┌────────────────────────┐
│  Kernel Entry          │  (kernel/arch/x86_64/kernel_entry.asm)
│  - Establish kernel entry state
│  - Call kmain_init()   │
└───────────┬────────────┘
            │
            ▼
┌──────────────────────────────────────────┐
│  kmain_init()                             │  (kernel/init/kernel.c)
│                                          │
│  1.  serial_init(), console_init()       │  - COM1, VGA
│  2.  Mask PIC; initialize paging/VMM     │  - Frame allocator and kernel mappings
│  3.  Install IDT, GDT and remap PIC      │  - IRQs remain masked
│  4.  Map heap pages; heap_init()         │  - 256 KiB mapped at 0xFFFF800001000000
│  5.  vfs_init(), syscall_init()          │  - VFS tables and syscall MSRs
│  6.  Initialize block cache/block/ATA    │  - Register ata0
│  7.  btrfs_init()                        │  - Register Btrfs; no root mount
│  8.  devfs_init(), register DevFS/MemFS  │  - Mount at /dev and /mem
│  9.  Install IRQ0/IRQ1 handlers          │  - IRQ1 remains masked
│ 10.  timer_init()                        │  - Program PIT at about 100 Hz
│ 11.  display_front_page()                │  - VGA splash screen
│ 12.  scheduler_bootstrap()               │  - Initialize signal, CoW and tasks
│ 13.  Unmask IRQ0; start scheduler        │  - hello for USERMODE_TEST, shell otherwise
└──────────────────────────────────────────┘
```

### Tasks Created in scheduler_bootstrap()

| Task | Priority | Mode | Purpose |
| ------ | ---------- | ------ | --------- |
| `idle` | 1 | Kernel | HLT loop, idle task |
| `blink` | 20 | Kernel | Console blinker task |
| `writer` | 15 | Kernel | Pong writer task |
| `counter` | 10 | Kernel | Counter display task |
| `shell` | 30 | Kernel | Interactive shell; started in the normal profile |
| `hello` | 5 normally / 40 in test | User (ring 3) | Embedded ELF; `make test` starts it first |

`task_sleep_ms()` currently ignores the requested duration and blocks without a timer
wake deadline, so the example tasks are not evidence of working periodic sleep.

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
          │                                   │
          ▼                                   ▼
    isr_common                            irq_common
          │                                   │
          ▼                                   ▼
    exception_handler()              irq_breadcrumb() + handler()
          │                                   │
          ▼                                   ├── IRQ0: timer_handler()
    Page fault handler or panic             │        └── scheduler_tick()
                                             └── IRQ1: keyboard_handler()
                                                      (handler installed;
                                                       IRQ1 masked at boot)
```

### IDT Gate Types

| Vector Range | Type | Purpose |
| ------------- | ------ | --------- |
| 0-7, 9-14, 16-31 | Interrupt Gate (0x8E) | CPU exceptions |
| 8 | Interrupt Gate + IST1 | Double Fault (dedicated IST stack) |
| 32-47 | Interrupt Gate (0x8E) | Hardware IRQs (PIC remapped to vectors 32-47) |
| 48-255 | Interrupt Gate (0x8E) | Reserved / spurious |

**IST1 (Interrupt Stack Table):** Double Fault (vector 8) uses IST1 to switch to a dedicated stack defined in the TSS, preventing triple faults when the current stack is corrupted.

### Interrupt Frame

```bash
On a privilege change (ring 3 → ring 0), the CPU pushes SS, RSP, RFLAGS, CS, RIP.
On an interrupt that stays at the same privilege level, it pushes only RFLAGS, CS,
RIP. The stub adds the vector and error-code slots; the common handler saves the
general-purpose registers. Consequently, the saved frame's RSP/SS fields are only
hardware-provided for privilege-changing interrupts.
```

### Timer IRQ Handler Flow

```bash
PIT IRQ0 (100Hz)
    │
    ▼
irq_common → timer_handler()
    │
    ├── Send EOI to PIC
    ├── Increment timer ticks and collect timer entropy
    └── scheduler_tick(frame)
            ├── Save current task registers
            ├── Select highest-priority READY task
            ├── Keep current task if it outranks the selected task
            └── Otherwise prepare a frame for the next task and return its RSP
```

---

## 4. Syscall Flow (SYSCALL/IRETQ)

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
│                 │                │ (kernel/arch/x86_64/     │
│                 │                │  syscall.asm)            │
│                 │                │ 1. Swap to kernel stack  │
│                 │                │ 2. Save user regs        │
│                 │                │ 3. Call syscall_handler()│
│                 │                │                 │        │
│                 │                │ syscall_handler()        │
│                 │                │ (kernel/arch/x86_64/     │
│                 │                │  syscall.c)              │
│                 │                │ switch(syscall_num)      │
│                 │                │   case SYS_WRITE: ...    │
│                 │                │   case SYS_FORK: ...     │
│                 │                │                          │
│                 │◀───────────────┤ 4. signal_deliver()     │
│  iretq          │                │ 5. Restore user regs     │
│                 │                │ 6. iretq to user         │
└─────────────────┘                └──────────────────────────┘
```

### Syscall Calling Convention

| Register | Purpose |
| ---------- | --------- |
| `rax` | Syscall number on entry; return value on return |
| `rdi` | arg1 |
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
| SYS_BRK | 34 | Set/query program break |
| SYS_ARCH_PRCTL | 35 | Configure architecture-specific thread state |
| SYS_OPENAT | 36 | Open relative to a directory fd |
| SYS_LSEEK | 37 | Seek in an open file |
| SYS_FSTAT | 38 | Get file status by fd |
| SYS_EXIT_GROUP | 39 | Exit process group |
| SYS_SET_TID_ADDRESS | 40 | Set thread ID address |
| SYS_CLOCK_GETTIME | 41 | Read clock |
| SYS_NANOSLEEP | 42 | Sleep |
| SYS_RT_SIGACTION | 43 | Set signal action |
| SYS_RT_SIGPROCMASK | 44 | Set signal mask |
| SYS_IOCTL | 45 | Device control |
| SYS_ACCESS | 46 | Check path access |
| SYS_DUP | 47 | Duplicate fd |
| SYS_DUP2 | 48 | Duplicate fd to a selected number |
| SYS_FUTEX | 49 | Futex operation |
| SYS_UNAME | 50 | System identity |
| SYS_READV | 51 | Scatter/gather read |
| SYS_WRITEV | 52 | Scatter/gather write |
| SYS_GETUID | 53 | Get user ID |
| SYS_GETGID | 54 | Get group ID |
| SYS_GETEUID | 55 | Get effective user ID |
| SYS_GETEGID | 56 | Get effective group ID |
| SYS_MADVISE | 57 | Memory advice |
| SYS_SIGALTSTACK | 58 | Configure alternate signal stack |
| SYS_GETTID | 59 | Get thread ID |
| SYS_CLONE | 60 | Create thread/process |
| SYS_SIGRETURN | 61 | Restore interrupted user context after a signal handler |

The syscall header also defines numbers 34–60 for a musl compatibility adapter.
Definitions do not imply complete Linux-compatible semantics; individual adapter
syscalls remain partial. The syscall numbers are ABI definitions, not proof that
every operation is fully implemented; the tested calls are listed in
[STATUS_MATRIX.md](./STATUS_MATRIX.md). `getenv()` and `setenv()` are implemented in
the user libc's local environment array, not as kernel syscalls or IPC.

The user-call convention supplies up to six arguments in `RDI`, `RSI`, `RDX`,
`R10`, `R8`, and `R9`. `syscall_entry` forwards these to the C dispatcher and passes
the saved context separately on the stack. `make test` exercises all six arguments
through anonymous `SYS_MMAP`; file-backed mapping and other multi-argument calls
still need dedicated coverage.

- `IA32_LSTAR` = `syscall_entry`
- `IA32_STAR` is configured with kernel selector `0x08` and user selector base `0x18`;
  the syscall return path uses `iretq`, not `sysret`.
- `IA32_FMASK` = 0x200 (clear IF on entry)
- `IA32_EFER.SCE` = 1 (enable the SYSCALL instruction)

### User Mode Transition

- `task_set_usermode()` creates a per-task page table and selects ring 3; it does not
  by itself establish the embedded program's stack.
- `scheduler_bootstrap()` loads the embedded hello ELF and maps its initial stack page.
- `scheduler_start()` builds an `iretq` frame (SS, RSP, RFLAGS, CS, RIP) for ring 3.
- `tss_init()` initializes the TSS; `tss_set_rsp0()` installs the active task's
  kernel stack for ring3→ring0 transitions.

---

## 5. Scheduler & Task Switching

```bash
Timer IRQ (~100 Hz)
        │
        ▼
Save current context ──▶ task_next_ready()
                               │
                    highest-priority READY task
                               │
             ┌─────────────────┴─────────────────┐
             ▼                                   ▼
 Keep current if it outranks             Switch to selected task
 selected READY task                     (prepare interrupt frame)
```

### Task States

```bash
                  ┌──────────────┐
                  │   READY      │  task_create()
                  └──────┬───────┘
                         │ scheduler picks
                         ▼
                  ┌──────────────┐
                  │   RUNNING    │
                  └──────┬───────┘
                         │ block / exit
              ┌──────────┴──────────┐
              ▼                     ▼
        ┌─────────┐           ┌──────────┐
        │ BLOCKED │           │ EXITING  │
        └────┬────┘           └────┬─────┘
             │                     │
             │ task_unblock()      │ parent collects via wait
             └──────▶ READY        └── task is then removed
```

`task_sleep_ms(ms)` currently discards `ms`, marks the task blocked and yields. There
is no timer wake-deadline processing in `scheduler_tick()`, so this sleep path does
not wake automatically.

### Context Switch (Timer-Driven)

1. Timer IRQ → `scheduler_tick(frame)`
2. Save all GPRs from `irq_frame_t*` to `current_task->context`
3. `task_next_ready()` → highest-priority READY task (ties follow task-list order)
4. If different task:
   - Switch page table if user mode (`vmm_switch_page_table`)
   - Update TSS.RSP0 for new task's kernel stack
   - Build an interrupt frame on the selected task's stack
   - Return new RSP → `irq_common` restores regs + `iretq`

### Scheduling Policy

- **Priority-based** (0-255, higher = more important)
- Each timer tick scans the task list for the highest-priority READY task.
- A lower-priority READY task does not preempt a RUNNING task. Equal-priority
  selection depends on task-list order; there is no priority aging or guaranteed
  round-robin fairness.
- `time_slice` is stored in the task structure but is not used by this selection path.
- Timer-driven switching is exercised in the QEMU integration profile; general
  kernel-task preemption and fairness are not established.

### Process Groups & Sessions

The task structure contains process group/session metadata:

- `pgid` — Process Group ID
- `sid` — Session ID
- `tty_fd` — Controlling terminal fd
- `process_group_next` / `session_next` — Link lists

### Capability Table

`task_t` contains a `cap_table_t*` field, and capability APIs define up to 128 slots.
The standard `task_create()` path does not allocate a per-task capability table, and
capability-based IPC is not covered by the integration test. A capability pointer
in the structure should not be read as proof of initialized per-task capability state.

- Each capability has `obj_id`, `rights` (bitmask), `gen` (anti-forgery counter)
- Object types: endpoint, memory, interrupt, port, device, thread, process

---

## 6. Memory Management

### Physical Memory (Page Frame Allocator)

The bitmap allocator uses 4 KiB frames and has a configured physical-address ceiling
of 4 GiB (`PHYS_MEMORY_END`). Its bitmap covers approximately 1,048,320 frames
(about 128 KiB); the boot memory map determines which frames are actually usable.

### Kernel Heap

```bash
First-Fit Allocator (kernel/mm/heap.c)
├── 4 MiB allocator arena at 0xFFFF800001000000
├── Header: size, magic, free flag
├── Coalescing on free()
└── Boot currently maps only the first 256 KiB of this arena
```

### Virtual Memory Manager (VMM)

```bash
Per-Task Page Tables (kernel/mm/vmm.c)
├── vmm_create_page_table()  → private lower-half tables + shared upper-half kernel mappings
├── vmm_map_page()              → 4-level walk, allocate intermediate tables
├── vmm_page_fault_handler() → Demand paging, CoW handling and user-fault termination
├── vmm_clone_page_table()   → fork() CoW (copy user half, share kernel half)
└── vmm_switch_page_table()  → load CR3
```

### Page Fault Handling

For a non-present fault, the handler allocates and zeroes a writable, non-executable
page only when it is within the current task's declared downward-growing stack
range. Stack growth is limited to 8 MiB, with a guard page at the lower boundary.
Other absent user addresses terminate the faulting task; this is not a full VMA
policy for `mmap` or other arbitrary regions.

```bash
vmm_page_fault_handler(err_code, cr2)
    │
    ├── Non-present address within declared user stack:
    │     → Enforce stack bounds and guard page
    │     → Allocate, zero and map a user page (writable, NX)
    ├── Present, write-protected user page marked PTE_COW:
    │     → cow_handle_fault() copies or makes the page writable
    ├── Other lower-half user fault:
    │     → mark current task EXITING with SIGSEGV status
    │
    └── Other faults:
          → kernel page fault is fatal
```

### Block Cache Layer

```bash
Block Cache (kernel/drivers/block_cache.c)
├── 64-entry LRU cache
├── Writeback support (sync, invalidate)
├── One 512-byte sector per entry, with dirty flag and access counter
└── Btrfs can use the cache after a device is mounted; normal boot does not mount root
```

### BLAKE2B Crypto

```bash
Crypto (kernel/lib/crypto.c)
├── BLAKE2B-256 implementation
├── Superblock checksum verification
└── Node checksum verification (B-tree integrity)
```

### Demand Paging in the User Stack Region

```bash
User stack-region fault at address X:
  if X is within the declared stack bounds and is not the guard page:
      → Demand-map a writable, NX page

The QEMU test verifies downward stack growth, page persistence, and termination at
the bottom guard page. Other out-of-range fault cases are not separately tested.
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
   │ /mem    │      │ registered│     │ /dev     │
   │ mounted │      │ not root- │     │ mounted  │
   └─────────┘      │ mounted  │     └──────────┘
                    └───────────┘
```

### Virtual Filesystem (VFS)

- `vfs_init()` initializes the VFS tables.
- DevFS is mounted at `/dev`; MemFS is mounted at `/mem`.
- `btrfs_init()` registers the Btrfs filesystem type but normal boot does not mount
  it as the root filesystem.
- Pipe syscalls use VFS descriptor routing; ordinary disk-backed file operations
  are not covered by the current QEMU integration test.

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

The Btrfs parser and VFS adapter are present, but a normal boot does not mount or
read a Btrfs volume. The Phase 1 in-memory write tracking is not durable disk write
support.

### Btrfs Features

- **Superblock** — Parsing and validation with BLAKE2B checksum
- **B-tree Navigation** — Tree search, lower-bound, leaf iteration
- **Node Cache** — 8-entry LRU cache
- **Structural Validation** — Bounds checking for leaf items
- **Multi-extent spanning reads** — Files spanning multiple extents
- **Hole handling** — Sparse file zero-fill

---

## 8. Signal & IPC Architecture

### Signals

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
signal_deliver()  (at syscall return)
    │
    ▼
For each pending signal:
  - Default handler → exit (SIGTERM, SIGSEGV, etc.)
  - SIG_IGN → skip
  - User handler → return to ring 3 at the handler, using the user-stack trampoline
  - Handler return → SYS_SIGRETURN restores the interrupted register and stack state
```

Pending signals with handlers are currently delivered at syscall-return boundaries.
The integration test covers self-sent SIGUSR1 at CPL3; asynchronous signal delivery
from timer/IRQ or fault contexts is not established. Page-fault SIGSEGV handling
marks the task EXITING rather than invoking a user signal handler.

### Pipes

```bash
pipe() → pipe_create()
    │
    ▼
Returns (read_fd, write_fd) in a dedicated descriptor range
    │
    ▼
pipe_write() ──▶ bounded ring buffer (4KB) ──▶ pipe_read()
                   Full write returns error;
                   empty read returns 0 (non-blocking)
```

### IPC (Message Queues)

```bash
ipc_send_msg() / ipc_recv_msg() / ipc_call() / ipc_notify()
    │
    ▼
Task IPC and capability/endpoint code (`kernel/task/ipc.c`, `kernel/ipc/`)

These APIs are separate from pipes and are not covered by `make test`; do not infer
end-to-end message or capability transfer from the pipe test.
```

### Synchronization Primitives

```bash
Spinlocks (`kernel/task/sync.c`)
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
    ata.c (PIO/DMA paths)   block_cache.c (64 sectors)
    ├─ ATA block device     ├─ 512-byte cache entries
    └─ registered as ata0   └─ LRU/writeback code
```

The drivers and cache are initialized at boot, but the release tests do not assert
disk I/O, DMA operation, or Btrfs reads.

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
    ┌───────────────────┐  ┌────────────────────┐
    │ Character Devices │  │ Entropy hooks      │
    │ /dev/null         │  │ Timer              │
    │ /dev/zero         │  │ Keyboard callback  │
    │ /dev/random       │  │ Mouse callback     │
    │ /dev/urandom      │  └────────────────────┘
    │ /dev/tty0-3       │
    │ /dev/fb           │
    └───────────────────┘
```

### /dev/random & /dev/urandom

- DevFS has a 256-byte XOR pool, a simple entropy counter, and an LFSR-based
  pseudo-random generator. Timer, keyboard, and mouse collection hooks exist.
- The random-device implementation is experimental and must not be treated as a
  cryptographically secure random-number generator.
- `/dev/random` returns zero bytes when its simple entropy estimate is below the
  threshold; it does not block the task waiting for entropy.
- Keyboard IRQ1 is masked in normal boot, and random-device behavior is not covered
  by the release tests.

### /dev/tty0-3 (Virtual Terminals)

- Four VT data structures and switching helpers are implemented.
- Keyboard input is not verified; IRQ1 is masked in normal boot.

### Framebuffer

```bash
┌───────────────────────────────────────────────┐
│ framebuffer.c / console.c                     │
│ Linear framebuffer from boot_params_t.fb      │
│ VBE (BIOS) or GOP (UEFI), 15/16/24/32 bpp     │
│ Mapped uncached; write/read self-test at boot │
│ VGA text mode 80x25 remains the fallback      │
│ Formatted output with 9 format specifiers     │
│ Front page display with NovaT branding        │
└───────────────────────────────────────────────┘
```

### PCI Enumeration

```bash
`kernel/drivers/pci.c` contains PCI enumeration and configuration-space helpers.
PCI discovery and device operation are not covered by the release tests.
```

ACPI and NVMe source files are present, but their hardware paths are not part of the
normal boot sequence or end-to-end verified. No xHCI, i915, or HDA driver is present
in the current source tree.

---

## 10. Key Data Structures

### Task State

```c
typedef enum {
    TASK_READY = 0,
    TASK_RUNNING = 1,
    TASK_BLOCKED = 2,
    TASK_EXITING = 3
} task_state_t;
```

### Task Control Block (`kernel/task/task.h`)

```c
typedef struct task {
    uint32_t pid;              /* Process ID */
    char name[32];             /* Task name */
    task_state_t state;        /* READY, RUNNING, BLOCKED, EXITING */
    uint8_t priority;
    uint32_t time_slice;        /* Present in the structure; not used by scheduler_tick() */
    uint32_t time_used;
    uint8_t ring;               /* 0=kernel, 3=user */
    uint64_t wake_tick;         /* Present, but timer wake processing is not implemented */
    void* wait_obj;
    struct task* wait_next;
    struct task* parent;
    struct task* first_child;
    struct task* sibling_next;
    int exit_code;
    uint64_t user_stack_top;
    uint64_t user_stack_base;
    uint32_t pgid, sid;
    int tty_fd;
    struct task* process_group_next;
    struct task* session_next;
    context_t context;
    uint8_t* stack;             /* Kernel stack */
    uint32_t stack_size;
    void* page_table;
    uint64_t brk_base, brk_current;
    uint64_t fs_base;
    int* tid_address;
    uint32_t uid, gid;
    uint32_t pending_signals;
    void* signal_handlers[32];
    void* signal_trampoline;
    uint8_t signal_active;
    context_t signal_context;
    struct task* next;
    cap_table_t* cap_table;     /* Pointer; task_create() does not allocate it */
} task_t;
```

### Interrupt Frame (`kernel/task/task.h`)

```c
typedef struct irq_frame {
    uint64_t r15, r14, r13, r12, r11, r10, r9, r8;
    uint64_t rbp, rdi, rsi, rdx, rcx, rbx, rax;
    uint64_t int_no, err_code;
    uint64_t rip, cs, rflags;
    uint64_t rsp, ss;           /* Hardware provides these on privilege change */
} irq_frame_t;
```

For a same-privilege IRQ, the CPU does not push `rsp` and `ss`; their corresponding
struct fields are not valid hardware-saved values on that path. Kernel-task timer
context switching is not independently validated.

### CPU Context (`kernel/task/task.h`)

```c
typedef struct {
    uint64_t r15, r14, r13, r12, r11, r10, r9, r8;
    uint64_t rdi, rsi, rdx, rcx, rbx, rax;
    uint64_t rbp, rsp, rip, rflags;
} context_t;
```

### Capability Table (`kernel/include/capability/capability.h`)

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

### Page Table (`kernel/include/mm/vmm.h`)

```c
typedef struct {
    uint64_t* pml4;  /* Kernel virtual address of PML4 */
} page_table_t;
```

### Synchronization Primitives (`kernel/task/sync.h`)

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
| `VMM_DEBUG=1` | 0 | Declared in `toolchain.mk`, but the root Makefile replaces `CFLAGS` afterward, so this define is not currently passed to kernel compilation |
| `USERMODE_TEST=1` | 0 | Boot embedded hello in ring 3 (used by `make test`) |
| `EXTRA_MINIMAL_SOURCES` | "" | Extra C files for minimal build |

### Targets

```bash
make              # Build kernel + os.img
make user         # Build standalone user programs in user_prog/
make user_progs   # Build the embedded hello object used by the kernel image
make test         # Ring-3 hello, fork/CoW, demand paging, pipe, signal, and shell assertions
make run          # QEMU framebuffer
make run-serial   # QEMU + serial log
make debug        # QEMU paused for GDB (port 1234)
make smoke-test   # Clean build + bounded QEMU run reaching [shell] ready within 60s
make bootloader-test # BIOS bootloader edge-case tests
make uefi-image    # Build UEFI removable-media image
make uefi-smoke-test # Boot UEFI image under OVMF
```

### Embedded Hello ELF Flow

The `hello` user program is compiled separately and embedded into the kernel image at build time:

| Step | Description |
| ------ | ------------- |
| 1. | `make -C user_prog hello` — Compiles `user_prog/hello.c` → `user_prog/build/hello` |
| 2. | `ld -r -b binary` — Embeds ELF binary into `build/hello_embed.o` |
| 3. | `ld -r` — Links embedded object into `build/kernel.elf` |
| 4. | `make test` sets `USERMODE_TEST=1` and starts hello in ring 3 via `iretq` |
| 5. | The embedded program forks; the child writes shared data, triggering a CoW fault, and the parent verifies its value is unchanged |
| 6. | It touches and verifies demand-paged stack pages |
| 7. | A forked child writes a pipe payload; the parent reads and verifies it |
| 8. | It sends SIGUSR1 to itself, verifies the handler runs at CPL3, and returns through the signal trampoline |

**Note:** `make smoke-test` uses the normal kernel-mode shell path. `make test` sets
`USERMODE_TEST=1` and asserts ring-3 entry, fork/CoW isolation, demand paging, pipe
transfer, signal delivery, task exit, and shell readiness in QEMU.

### Cross-Compiler

- The root Makefile uses host GCC/binutils by default; `CROSS_COMPILE` can select an
  alternate toolchain prefix.
- NASM is required from `PATH`; QEMU is optional for building and required for smoke tests.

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
├── mm/paging.c                   Page frame allocator
├── mm/heap.c                     Kernel heap allocator
├── mm/vmm.c                      Virtual memory manager
├── mm/cow.c/.h                   Copy-on-write
├── task/task.c/.h                Task management + scheduler
├── task/signal.c/.h              Signal framework
├── task/sync.c/.h                Synchronization primitives
├── task/ipc.c/.h                 Message queues / IPC
├── task/pipe.c/.h                Pipe IPC
├── ipc/capability.c              Capability operations
├── ipc/message.c/.h              IPC message structures
├── ipc/endpoint.c/.h             Endpoint objects
├── ipc/portal.c/.h               Portal IPC
├── fs/vfs.c                      Virtual filesystem (header in include/fs/)
├── fs/devfs.c                    Device filesystem (header in include/fs/)
├── fs/btrfs/btrfs.c/.h           Btrfs filesystem
├── fs/btrfs/btrfs_tree.c/.h      B-tree navigation
├── fs/btrfs/btrfs_trans.c/.h     Btrfs transactions
├── drivers/pci.c                 PCI enumeration (header in include/drivers/)
├── drivers/acpi.c                ACPI table parser
├── drivers/nvme.c                NVMe source; not initialized in normal boot
├── drivers/ata.c                 ATA PIO/DMA driver
├── drivers/block.c               Block device layer
├── drivers/block_cache.c         64-entry LRU block cache
├── drivers/console.c             VGA text mode
├── drivers/framebuffer.c         Framebuffer support
├── drivers/keyboard.c            PS/2 keyboard handler
├── drivers/serial.c              COM1 serial port
├── drivers/timer.c               PIT timer driver
├── exec/elf.c                    ELF loader (header in include/exec/)
├── exec/usermode.c/.h            User mode transitions
├── lib/crypto.c                  BLAKE2B implementation
├── lib/debug.c                   Debug logging
├── lib/string.c                  String utilities
├── lib/libc.c                    Minimal kernel-side libc shim
├── shell/shell.c/.h              Interactive shell
├── shell/minimal_shell.c         Minimal shell
├── debug/kgdb.c                  GDB stub (compiled by default; initialized at scheduler bootstrap)
├── debug/kdump.c                 Crash dump code (compiled; initialization deferred)
├── include/                        Public kernel headers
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
- **Debug level API** — `debug_set_level()` is provided by the kernel logging subsystem.
- **KGDB** — Initialized during scheduler bootstrap; remote GDB interaction is not
  covered by the QEMU release tests.

### QEMU Debug Flags

```bash
qemu-system-x86_64 -d int,cpu_reset -no-reboot ...
```

### .gdbinit

Pre-configured: `gdb build/kernel.elf` auto-connects, sets breakpoints at `scheduler_start` and `scheduler_bootstrap`.

---

## 13. Known Limitations

See [STATUS_MATRIX.md](./STATUS_MATRIX.md#what-the-tests-do-not-establish) for the
current verified/unverified boundary and known limitations.

---

## 14. Revision History

| Date | Changes |
| ---------- | ------- |
| 2026-11-16 | Documented firmware-backed reservations, address-space reclamation, bounded stack demand paging, and six-argument mmap integration coverage. |
| 2026-11-15 | Audited architecture claims against the current source; corrected the boot sequence, syscall return path/ABI and argument-forwarding limitation, scheduler policy, task privilege levels, memory limits, page-fault behavior, driver status, and source paths. |
| 2026-11-15 | Documented the `make test` evidence for fork/CoW, demand paging, ring-3 signal delivery/return, and pipe transfer; separated those results from unverified Btrfs and hardware paths. |
| 2026-11-09 | Added the source-tree map and documented the boot contract, public-header layout, and kernel/debug sources. |
| 2026-09-04 | Expanded the initial architecture reference with interrupt, scheduler, memory, filesystem, IPC, driver, and debugging sections; several early scheduler and hardware claims were corrected in the 2026-11-15 audit. |
| 2026-09-02 | Initial architecture documentation |
