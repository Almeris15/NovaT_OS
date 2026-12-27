# NovaT_OS Architecture Documentation

**Last Updated:** 2026-12-08

---

## Cross-References

This document describes the system architecture and implementation state. For current status:

- See [ROADMAP.md](ROADMAP.md) for scope, track dependencies, release gates, deferred features, and crash recovery planning
- See [STATUS_MATRIX.md](STATUS_MATRIX.md) for implemented/initialized/tested markers and verified/unverified boundaries

---

## Table of Contents

| # | Section | Description |
| --- | --------- | ------------- |
| 0 | [Source Tree Map](#0-source-tree-map) | Kernel directory layout and source file locations |
| 1 | [Memory Layout](#1-memory-layout) | Virtual address space, page tables, kernel/user split |
| 2 | [Boot Flow](#2-boot-flow) | BIOS/UEFI loader handoff and kernel init sequence |
| 3 | [Interrupt & Exception Flow](#3-interrupt--exception-flow) | IDT gates, IRQ routing, timer/keyboard handlers |
| 4 | [Syscall Flow](#4-syscall-flow-syscalliretq) | SYSCALL entry, syscall ABI, IRETQ return |
| 5 | [Scheduler & Task Switching](#5-scheduler--task-switching) | Timer scheduling and context switch |
| 6 | [Memory Management](#6-memory-management) | Page frame allocator, heap, VMM, CoW fork |
| 7 | [Filesystem Architecture](#7-filesystem-architecture) | VFS, BTRFS, MemFS, DevFS |
| 8 | [Signal & IPC Architecture](#8-signal--ipc-architecture) | Signals, pipes, message queues, synchronization |
| 9 | [Device Driver Model](#9-device-driver-model) | Block devices, character devices, platform and trust devices |
| 10 | [Key Data Structures](#10-key-data-structures) | Task, irq_frame, context, capability, page_table |
| 11 | [Build System](#11-build-system) | Makefile variables, targets, cross-compiler |
| 12 | [Debugging](#12-debugging) | GDB, serial logging, COM1 breadcrumbs |
| 13 | [Known Limitations](#13-known-limitations) | Current limitations and known issues |
| 14 | [Security Testing Matrix](#14-security-testing-matrix) | Security gates and pointers to current status |
| 15 | [Crash Recovery Plan](#15-crash-recovery-plan) | Current state and requirements for durability gate G6 |
| 16 | [CI Test Coverage Mapping](#16-ci-test-coverage-mapping) | CI job-to-gate mappings |
| 17 | [Deferred Features Tracking](#17-deferred-features-tracking) | Future work outside current release scope |
| 18 | [Change Advisory and Rollback Process](#18-change-advisory-and-rollback-process) | Change notification and rollback strategies |
| 19 | [Revision History](#19-revision-history) | Document change log |

---

## 0. Source Tree Map

```text
NovaT_OS/
├── kernel/
│   ├── arch/x86_64/          # Architecture-specific code (x86-64)
│   │   ├── gdt.c/ .asm       # Global Descriptor Table
│   │   ├── idt.c/ .asm       # Interrupt Descriptor Table
│   │   ├── pic.c/            # Programmable Interrupt Controller
│   │   ├── apic.c/           # Local APIC init, EOI and timer calibration
│   │   ├── tss.c/            # Task State Segment
│   │   ├── syscall.c/ .asm   # SYSCALL entry and IRETQ return path
│   │   └── kernel_entry.asm  # 64-bit kernel entry point
│   ├── boot/
│   │   ├── boot_contract.h   # Bootloader-kernel contract (memory map, symbols)
│   │   ├── measured_boot.c   # Kernel PCR extension and event-log publication
│   │   └── tcg2_eventlog.h   # Bounded TCG2 Spec ID/Event2 parser
│   ├── debug/                # Kernel debugging (included in the default build)
│   │   ├── kgdb.c            # GDB remote serial protocol stub
│   │   └── kdump.c           # Kernel crash dump infrastructure
│   ├── drivers/              # ATA/AHCI/block, cache, console, keyboard, PCI, ACPI, TPM, NVMe, xHCI, USB HID, RTC, time, e1000
│   ├── net/                  # Polled Ethernet/ARP/IPv4/ICMP/UDP stack and G14 self-test
│   ├── exec/                 # ELF loader and user mode
│   │   ├── elf.c             # ELF64 loader
│   │   └── usermode.c/.h     # User-mode transitions (iretq frame setup)
│   ├── fs/                   # Filesystems
│   │   ├── vfs.c             # Virtual filesystem layer + MemFS (/mem)
│   │   ├── devfs.c           # Device filesystem (/dev)
│   │   └── btrfs/            # Btrfs filesystem (headers in include/fs/)
│   │       ├── btrfs.c       # Btrfs superblock, inode lookup
│   │       ├── btrfs_tree.c  # B-tree navigation
│   │       └── btrfs_trans.c # S1 block-level redo journal (commit/replay/abort)
│   ├── init/                 # Kernel entry and boot sequence
│   │   ├── kernel.c          # kmain_init(), scheduler_bootstrap()
|   |   └── panic.c           # Panic handler and kernel halt
│   ├── ipc/                  # Capability-based IPC
│   │   ├── capability.c      # Capability operations
│   │   ├── message.c/.h      # IPC message structures
│   │   ├── endpoint.c/.h     # Endpoint objects (send/recv queues)
│   │   └── portal.c/.h       # Portal IPC
│   ├── lib/                  # Kernel-side libraries
│   │   ├── string.c          # String utilities
│   │   ├── libc.c            # Minimal kernel-side libc shim
│   │   ├── panic.c           # Kernel panic implementation
│   │   ├── crypto.c          # BLAKE2B
│   │   └── debug.c           # Debug logging
│   ├── mm/                   # Memory management
│   │   ├── paging.c          # Page frame allocator
│   │   ├── heap.c            # Kernel heap allocator
│   │   ├── vmm.c             # Virtual memory manager (paging, faults)
│   │   ├── cow.c/.h          # Copy-on-write fork support
│   │   ├── oom_handler.c     # Frame-pressure policy
│   │   └── memtest.c         # MEMORY_TEST fault-injection suite
│   ├── shell/                # Interactive shell
│   │   ├── shell.c/.h        # Shell command loop
│   │   └── minimal_shell.c   # Minimal shell (MINIMAL builds)
│   ├── task/                 # Task management and scheduler
│   │   ├── task.c            # Task creation, scheduler_tick(), context switch
│   │   ├── signal.c/.h       # Signal delivery and handling
│   │   ├── sync.c/.h         # Spinlocks, mutexes, semaphores
│   │   ├── ipc.c/.h          # Message queues / IPC
│   │   ├── pipe.c/.h         # Pipe IPC
│   │   └── schedtest.c       # SCHEDULER_TEST stress program
│   ├── include/              # Public headers
│   │   ├── arch/x86_64/
│   │   ├── boot/
│   │   ├── capability/
│   │   ├── debug/
│   │   ├── drivers/
│   │   ├── exec/
│   │   ├── fs/
│   │   ├── ipc/
│   │   ├── lib/
│   │   ├── mm/
│   │   ├── net/
│   │   ├── shell/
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

### 0.1 Key Layout Decisions

| Area | Location | Notes |
| ------ | ---------- | ------- |
| Capability/IPC | `kernel/ipc/` and `kernel/task/` | Capability objects and message IPC are separate from task pipes |
| Debug support | `kernel/debug/` | KGDB and kdump are compiled by default; KGDB initializes at scheduler bootstrap, kdump does not |
| Boot contract | `kernel/boot/boot_contract.h` | Shared bootloader↔kernel contract |
| Kernel libc | `kernel/lib/libc.c` | Minimal shim; user programs use `user_prog/libc/libc.c` |
| User programs | `user_prog/` | Built separately; the root build packages a curated static subset under `/bin` |

### 0.2 Include Path Convention

Public headers live under `kernel/include/`, mirroring the source subtrees; the
source tree map above abbreviates `.h` files next to their implementation:

- Source: `kernel/mm/vmm.c` → Header: `kernel/include/mm/vmm.h`
- Source: `kernel/fs/btrfs/btrfs_trans.c` → Header: `kernel/include/fs/btrfs_journal.h`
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
│ 0x0000800000000000 ── user-space limit                      │
│                    User Space (Per-Task)                    │
│  ┌─────────────────────────────────────────────────────┐    │
│  │ User Stack (embedded test grows down on faults)     │    │
│  │  ─────────────────────────────────────────────────  │    │
│  │ Enforced stack guard page at the growth limit       │    │
│  │  ─────────────────────────────────────────────────  │    │
│  │ Other user addresses (32-region VMA table)           │    │
│  │  ─────────────────────────────────────────────────  │    │
│  │ BSS / Data / Text (ELF segments)                    │    │
│  └─────────────────────────────────────────────────────┘    │
│ 0x0000000000400000 ── Embedded hello load address           │
└─────────────────────────────────────────────────────────────┘
```

### 1.1 Key Addresses

| Address / setting | Value | Description |
| -------- | ------- | ------------- |
| `KERNEL_BASE` | `0xFFFF800000000000` | Higher-half kernel mapping base |
| Embedded hello stack top | `0x0000007FFFFFF000` | Initial stack pointer used by `scheduler_bootstrap()` |
| User stack growth limit | `8 MiB` | Limit enforced by the page-fault handler for the configured stack |
| Lower-half user limit | `0x0000800000000000` | Literal boundary checked by the page-fault handler |
| `USER_PROGRAM_BASE` | `0x400000` | ELF load address |
| `PHYS_MEMORY_START` | `0x100000` | Allocator lower bound; reserved ranges are excluded from usable frames |
| `PHYS_MEMORY_END` | `0x100000000` | Allocator upper bound (4 GiB); usable frames depend on the boot memory map |
| Kernel heap base | `0xFFFF800100000000` | `HEAP_START` in `kernel/mm/heap.c` (`KERNEL_BASE` + 4 GiB); `kmain_init()` maps the full 4 MiB arena |

### 1.2 Page Table Structure (4-Level Paging)

```bash
PML4 (512 entries) → PDPT (512 entries) → PD (512 entries) → PT (512 entries) → 4KB Page
     [511]                [511]              [511]             [511]
   Kernel Space       Kernel Space       Kernel Space      Kernel Space
   (256-511)          (256-511)          (256-511)         (256-511)

   User Space         User Space         User Space        User Space
   (0-255)            (0-255)            (0-255)           (0-255)
```

Task page tables copy the kernel's lower-half supervisor identity mappings into
private page-table pages and share the upper-half kernel PML4 entries. Lower-half
addresses are not automatically user-accessible: user ELF pages must carry
`PTE_USER` at each level, and the embedded hello loader splits the relevant 2 MiB
huge page before mapping its 4 KiB user pages.

IST1 (Interrupt Stack Table) is used for the Double Fault handler (vector 8) and
IST2 for NMI (vector 2), so both survive a corrupted kernel stack.

---

## 2. Boot Flow

The BIOS and UEFI loaders are separate entry paths. The sequence below describes
the shared kernel initialization after control reaches `kmain_init()`. On UEFI,
the loader verifies and measures the kernel into PCR 4 before `ExitBootServices`,
then hands the ACPI RSDP and a bounded TCG2 event log to the kernel in boot
contract v3. BIOS leaves the TCG2 log fields empty.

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
┌──────────────────────────────────┐
│  Kernel Entry                    │  (kernel/arch/x86_64/kernel_entry.asm)
│  - Establish kernel entry state  │
│  - Call kmain_init()             │
└───────────┬──────────────────────┘
            │
            ▼
┌──────────────────────────────────────────┐
│  kmain_init()                            │  (kernel/init/kernel.c)
│                                          │
│  1.  serial_init(), console_init()       │  - COM1, VGA
│  2.  Mask all PIC IRQs                   │  - 0xFF to 0x21/0xA1
│  3.  paging_init_allocator(), vmm_init() │  - Frame allocator and kernel mappings
│  4.  init_boot_framebuffer()             │  - Map VBE/GOP; console follows the framebuffer
│  5.  idt_install(), gdt_install()        │  - Load IDT/GDT, then remap PIC to 0x20
│  6.  Map 4 MiB heap; heap_init()         │  - 0xFFFF800100000000
│  7.  ACPI discovery                      │  - UEFI uses the handed-off RSDP; BIOS scans firmware memory
│  8.  tpm_init()                          │  - Optional ACPI TPM2 TIS/CRB interface
│  9.  PCI enumeration                     │  - Platform discovery; failures do not halt boot
│ 10.  LAPIC init (q35 profile)            │  - Map and enable the local APIC
│ 11.  vfs_init(), syscall_init()          │  - VFS tables and syscall MSRs
│ 12.  Block cache/block/ATA/AHCI          │  - Register ata0+ or ahci0+; storage is optional
│ 13.  xhci_init()                         │  - Reset/start controller; enumerate and arm HID
│ 14.  net_init()                          │  - Optional polled e1000 and G14 network stack
│ 15.  btrfs_init()                        │  - Register Btrfs; no system-root mount
│ 16.  devfs_init(), register DevFS/MemFS  │  - Mount at /dev and /mem
│ 17.  measured_boot_init(), user archive  │  - UEFI log; register curated /bin archive
│ 18.  persist_mount() (VM_STORAGE only)   │  - Optional data volume at /persist
│ 19.  IRQ0/IRQ1 handlers, keyboard_init() │  - IRQs remain masked until scheduler setup
│ 20.  timer_init(); LAPIC timer if ready  │  - PIT ~100 Hz, or LAPIC at 100 Hz
│ 21.  time_init()                         │  - Anchor UTC wall clock from the CMOS RTC
│ 22.  display_front_page()                │  - Framebuffer splash (VGA fallback)
│ 23.  scheduler_bootstrap()               │  - Test tasks, /persist/init, or shell
└──────────────────────────────────────────┘
```

### 2.1 Tasks Created in scheduler_bootstrap()

| Task | Priority | Mode | Purpose |
| ------ | ---------- | ------ | --------- |
| `idle` | 1 | Kernel | HLT loop, idle task |
| `blink` | 20 | Kernel | Console blinker task |
| `writer` | 15 | Kernel | Pong writer task |
| `counter` | 10 | Kernel | Counter display task |
| `shell` | 30 | Kernel | Interactive shell; the first started task in the normal profile |
| `vmtime` | 35 | Kernel | `VM_TIME_TEST=1` clock self-test; reports and then idles |
| `nettest` | 36 | Kernel | `NET_TEST=1` G14 self-test; polls for the host-forwarded UDP echo |
| embedded image | 5 normally / 40 in test | User (ring 3) | `hello` normally, `hello` at 40 for `make test`, or `mtest`/`stest` at 40 in the memory/scheduler profiles. Created in every profile, but started first only in the test profiles. |

With `VM_STORAGE=1`, a valid `/persist/init` ELF is loaded from the persistent
data volume and started before the shell. If the volume or init program is
missing or rejected, boot falls back to the shell. This profile does not make
`/persist` the system root.

`task_sleep_ms()` converts milliseconds to a rounded-up 100 Hz tick deadline.
`make scheduler-test` verifies deadline wakeup, nanosleep rounding and bounds,
timer-preemptive equal-priority fairness, and a 60-second stress run.

---

## 3. Interrupt & Exception Flow

```bash
┌─────────────────────────────────────────────────────────────────┐
│                    CPU Interrupt/Exception                      │
└─────────────────────┬───────────────────────────────────────────┘
                      │
          ┌───────────┴───────────────────────┐
          ▼                                   ▼
    Exception (0-31)                    Hardware IRQ (32-47) or LAPIC vector
          │                                   │
          ▼                                   ▼
    ISR Stub                               IRQ Stub
          │                                   │
          ▼                                   ▼
    isr_common                            irq_common
          │                                   │
          ▼                                   ▼
    exception_dispatch()             irq_dispatch() → handler()
          │                                   │
          ▼                                   ├── IRQ0 or vector 0xF0: timer_handler()
    Page fault handler or panic               |     └── scheduler_tick()
                                              └── IRQ1: keyboard_handler()
                                                  (unmasked when the scheduler starts)
```

### 3.1 IDT Gate Types

| Vector Range | Type | Purpose |
| ------------- | ------ | --------- |
| 0-7, 9-14, 16-31 | Interrupt Gate (0x8E) | CPU exceptions |
| 2 | Interrupt Gate + IST2 | NMI (dedicated IST stack) |
| 8 | Interrupt Gate + IST1 | Double Fault (dedicated IST stack) |
| 32-47 | Interrupt Gate (0x8E) | Hardware IRQs (PIC remapped to vectors 32-47) |
| 0xF0 (240) | Interrupt Gate (0x8E) | LAPIC timer on the `q35` profile |
| 0xFF (255) | Interrupt Gate (0x8E) | LAPIC spurious-interrupt vector |
| 48-239, 241-254 | Interrupt Gate (0x8E) | Reserved; unexpected vectors are logged |

**IST (Interrupt Stack Table):** Double Fault (vector 8) uses IST1 and NMI
(vector 2) uses IST2, each switching to a dedicated stack defined in the TSS so a
corrupted kernel stack cannot cause a triple fault.

### 3.2 Interrupt Frame

```bash
In 64-bit mode, the CPU saves SS, RSP, RFLAGS, CS, and RIP for both privilege-
changing and same-privilege interrupts. The stub adds vector and error-code slots;
the common handler saves the general-purpose registers. This gives the scheduler
the interrupted RSP for both user and kernel tasks.
```

### 3.3 Timer IRQ Handler Flow

```bash
PIT IRQ0 (pc) or LAPIC vector 0xF0 (q35), both at 100 Hz
    │
    ▼
irq_common → irq_dispatch() → timer_handler()
    │
    ├── Increment timer ticks and collect timer entropy
    └── scheduler_tick(frame)
            ├── Save current task registers
            ├── Select highest-priority READY task
            ├── Keep current task if it outranks the selected task
            └── Otherwise prepare a frame for the next task and return its RSP

irq_dispatch() sends the PIC EOI (or `lapic_eoi()` for vector 0xF0) after the
handler returns. `sys_yield()` also raises `int $0x20`, but that path reschedules
without advancing the tick counters.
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

### 4.1 Syscall Calling Convention

| Register | Purpose |
| ---------- | --------- |
| `rax` | Syscall number on entry; return value on return |
| `rdi` | arg1 |
| `rsi` | arg2 |
| `rdx` | arg3 |
| `r10` | arg4 (syscall clobbers rcx) |
| `r8` | arg5 |
| `r9` | arg6 |

### 4.2 Syscall Numbers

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

### 4.3 User Mode Transition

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

### 5.1 Task States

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

`task_sleep_ms(ms)` records a rounded-up timer deadline and yields; the scheduler
wakes the task when that deadline expires.

### 5.2 Context Switch (Timer-Driven)

1. Timer IRQ → `scheduler_tick(frame)`
2. Save all GPRs from `irq_frame_t*` to `current_task->context`
3. `task_pick_next(current_task)` → highest-priority READY task (equal priorities
   are selected round-robin after the current task)
4. If different task:
   - Switch page table if user mode (`vmm_switch_page_table`)
   - Update TSS.RSP0 for new task's kernel stack
   - Build a complete IRET frame without overwriting the selected task's live stack
   - Return new RSP → `irq_common` restores regs + `iretq`

### 5.3 Scheduling Policy

- **Priority-based** (0-255, higher = more important)
- Each timer tick scans the task list for the highest-priority READY task.
- A lower-priority READY task does not preempt a RUNNING task. Equal-priority
  tasks are selected round-robin after the current task; there is no priority aging.
- `time_slice` is stored in the task structure but is not used by this selection path.
- `make scheduler-test` verifies timer preemption and fairness for equal-priority
  user tasks, kernel-task switching, deadline wakeups, and a 60-second QEMU stress run.

### 5.4 Process Groups & Sessions

The task structure contains process group/session metadata:

- `pgid` — Process Group ID
- `sid` — Session ID
- `tty_fd` — Controlling terminal fd
- `process_group_next` / `session_next` — Link lists

### 5.5 Capability Table

`task_t` contains a `cap_table_t*` field, and capability APIs define up to 128 slots.
The standard `task_create()` path does not allocate a per-task capability table, and
capability-based IPC is not covered by the integration test. A capability pointer
in the structure should not be read as proof of initialized per-task capability state.

- Each capability has `obj_id`, `rights` (bitmask), `gen` (anti-forgery counter)
- Object types: endpoint, memory, interrupt, port, device, thread, process

---

## 6. Memory Management

### 6.1 Physical Memory (Page Frame Allocator)

The bitmap allocator uses 4 KiB frames and has a configured physical-address ceiling
of 4 GiB (`PHYS_MEMORY_END`). Its bitmap covers approximately 1,048,320 frames
(about 128 KiB); the boot memory map determines which frames are actually usable.

### 6.2 Kernel Heap

```bash
First-Fit Allocator (kernel/mm/heap.c)
├── 4 MiB allocator arena at 0xFFFF800100000000 (KERNEL_BASE + 4 GiB)
├── Header: size, magic, free flag
├── Coalescing on free()
└── kmain_init() maps the full 4 MiB before heap_init()
```

### 6.3 Virtual Memory Manager (VMM)

```bash
Per-Task Page Tables (kernel/mm/vmm.c)
├── vmm_create_page_table()  → private lower-half tables + shared upper-half kernel mappings
├── vmm_map_page()              → 4-level walk, allocate intermediate tables
├── vmm_page_fault_handler() → Demand paging, CoW handling and user-fault termination
├── vmm_clone_page_table()   → fork() CoW (copy user half, share kernel half)
└── vmm_switch_page_table()  → load CR3
```

### 6.4 Page Fault Handling

For a non-present fault, the handler allocates and zeroes a writable, non-executable
page only when it falls inside the current task's VMA table: an arbitrary
grow-down mapping or the declared downward-growing stack range (stack growth is
limited to 8 MiB with a guard page at the lower boundary). The fixed 32-region
VMA table supports split/merge on partial `munmap`/`mprotect` and file-backed
`MAP_PRIVATE` private copies. Other absent user addresses terminate the faulting
task; structural page-table corruption remains fatal.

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
    └── Other faults:
          → kernel page fault is fatal
```

### 6.5 Block Cache Layer

```bash
Block Cache (kernel/drivers/block_cache.c)
├── 64-entry LRU cache, one 512-byte sector per entry
├── Dirty flag plus access counter; write-back on sync, invalidate, and eviction
├── A dirty entry is never dropped when its write-back fails (read/write return -1)
└── Btrfs can use the cache after a device is mounted; normal boot does not mount root
```

`make storage-test` asserts cache hit, invalidate, dirty write-back, clean eviction,
and dirty eviction on both the ATA (`pc`) and AHCI (`q35`) profiles. The gate reads
and writes raw fixture sectors; no filesystem read is asserted yet.

### 6.6 BLAKE2B Crypto

```bash
Crypto (kernel/lib/crypto.c)
├── BLAKE2B-256 implementation
├── Superblock checksum verification
└── Node checksum verification (B-tree integrity)
```

### 6.7 Demand Paging in the User Stack Region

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
│                        (kernel/fs/vfs.c)                        │
│  open, close, read, write, stat, mkdir, rmdir, unlink, readdir  │
└─────────────────────────┬───────────────────────────────────────┘
                          │
        ┌─────────────────┼─────────────────┐
        ▼                 ▼                 ▼
   ┌─────────┐      ┌───────────┐     ┌──────────┐
   │ MemFS   │      │   Btrfs   │     │  DevFS   │
   │ /mem    │      │ registered│     │ /dev     │
   │ mounted │      │ not root- │     │ mounted  │
   └─────────┘      │ mounted   │     └──────────┘
                    └───────────┘
```

### 7.1 Virtual Filesystem (VFS)

- `vfs_init()` initializes the VFS tables.
- DevFS is mounted at `/dev`; MemFS is mounted at `/mem`.
- `btrfs_init()` registers the Btrfs filesystem type but normal boot does not mount
  it as the system root. With `VM_STORAGE=1`, the separate NovaT-extended Btrfs
  data disk is mounted at `/persist`; this is not a general root-mount path.
- The packaged `/bin` archive is registered during boot. Pipe syscalls use VFS
  descriptor routing, and the Btrfs test gates exercise disk-backed file reads and
  writes on disposable fixtures; a general-purpose persistent root remains
  unimplemented.

### 7.2 Btrfs Read Path

```bash
btrfs_read()
    │
    ▼
btrfs_tree_search_ge()  ──▶ btrfs_load_node() (block cache)
    │                         (4KB node via block cache read)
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

`make btrfs-test` verifies this path against a real-format fixture, including
tree navigation, VFS `ls`/`cat`/`stat`, and metadata/data checksum rejection.

### 7.3 Btrfs Writable Data Path (S3)

```bash
btrfs_write()
    │
    ▼
Read only the covered range through the checksum-verified path
    │
    ▼
Merge up to 64 KiB of new bytes (range expanded to at most 192 KiB)
    │
    ▼
Allocate one contiguous run; journal 4 KiB blocks and BLAKE2b checksums
    │
    ▼
Path-copy FS/csum/root trees, plan and update extent tree/block-group accounting (A2b/A3)
    │
    ▼
Journal superblock and allocator state; commit; update mounted roots only after commit

btrfs_mkdir() / btrfs_rmdir() / btrfs_unlink()
    │
    ▼
Path-copy metadata through the S1 journal (S2/A2b)

btrfs_sync()  — synchronous writes already crossed the journal commit point
```

The Btrfs parser and VFS adapter are present, but a normal boot does not mount a
Btrfs volume as the system root. The optional G12 `/persist` volume is a separate
NovaT-extended data disk. S2–S4 writes are verified on disposable `NVTALLOC`
fixtures; writes are range-based in 64 KiB commits with 128 KiB extents (files
capped at 16 MiB), and each commit applies path-copy B-tree updates to the
filesystem, checksum, root, and extent trees and incrementally updates per-chunk
block-group accounting (A2b/A3). The extent tree covers the SYSTEM chunk's static
tree block and the `NVTALLOC` mixed chunk with one ref per extent (no snapshots,
clones, compression, or shared-ref semantics), the journal is not a Btrfs log
tree, and physical-media durability is unverified. Images modified through this
path are not claimed to be generally interoperable with other Btrfs
implementations; `make btrfs-interop-test` checks that boundary, and
`make btrfs-repair-test` covers conservative host-side single-metadata-checksum
repair. TCG benchmark results are recorded by `make btrfs-bench-test`; KVM
remains unverified on the development host because `/dev/kvm` is inaccessible.

### 7.4 Btrfs Durability (S4)

`make storage-crash-test` drives the G6 power-loss matrix over disposable writable
fixtures. A control block in each fixture's reserved pre-journal area (0x1F000) selects a scenario and
boot phase, so one kernel image can be killed and rebooted at every point without
changing the on-disk format. The host independently checks the trees, extent tree,
journal header, data checksums, and allocator generation between boots.

Every injected failure has a defined outcome:

| Injected failure | Recovery behavior |
| ---------------- | ----------------- |
| Interrupted transaction before the COMMITTED header | Entries are durable but invisible; the previous committed state survives and replay does nothing. |
| Interrupted transaction after the COMMITTED header | The next mount replays the committed entries before reading any tree block. |
| Torn newest journal header | Mount falls back to the previous applied commit and logs the fallback. |
| Corrupt superblock | Mount fails with `Superblock validation failed`; the device is not written. |
| Corrupt metadata tree block | Node/tree validation fails at mount with a diagnostic; the device is not written. |
| Corrupt file data block | The read fails its BLAKE2b `EXTENT_CSUM` check and returns no bytes; unrelated files remain readable. |

The crash hook writes and syncs the journal entries before halting, so the
pre-commit and post-commit cases differ only in whether the COMMITTED header
reached the device. Blocks freed by a transaction are not reused before that
point, which is why an interrupted update leaves the previous generation intact.
Physical-media writes remain disabled by construction: `mount <dev> /disk rw`
requires the NovaT `NVTALLOC` allocator state block, which only the disposable
fixtures carry. Hardware power-loss validation remains H0/H1 work.

### 7.5 Btrfs Features

- **Superblock** — Parsing and validation with BLAKE2B checksum
- **B-tree Navigation** — Tree search, lower-bound, leaf iteration
- **Node Cache** — 8-entry round-robin (direct-mapped) node cache
- **Structural Validation** — Bounds checking for leaf items
- **Multi-extent spanning reads** — Files spanning multiple extents
- **Hole handling** — Sparse file zero-fill
- **Extent tree** — `EXTENT_ITEM`/`METADATA_ITEM` records with inline refs and a
  mixed-chunk `BLOCK_GROUP_ITEM`, rebuilt and journaled with each commit (A3)

---

## 8. Signal & IPC Architecture

### 8.1 Signals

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

### 8.2 Pipes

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

### 8.3 IPC (Message Queues)

```bash
ipc_send_msg() / ipc_recv_msg() / ipc_call() / ipc_notify()
    │
    ▼
Task IPC and capability/endpoint code (`kernel/task/ipc.c`, `kernel/ipc/`)

These APIs are separate from pipes and are not covered by `make test`; do not infer
end-to-end message or capability transfer from the pipe test.
```

### 8.4 Synchronization Primitives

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

### 9.1 Block Devices

```bash
┌────────────────────────────────────────────────────┐
│ block.c (layer)                                    │
│ block_register(name, ops, ctx, sector_size)        │
│ block_read/write(device, lba, count, buffer)       │
│ Range checks reject zero-length and 32-bit wrap    │
└────────────────────┬───────────────────────────────┘
                     │
       ┌─────────────┴──────────────┐
       ▼                            ▼
    ata.c (PIO + bus-master DMA)  ahci.c (AHCI DMA)
    ├─ ata0/ata1 devices          ├─ ahci0/ahci1 ports
    └─ PC legacy IDE profile      └─ q35 SATA profile

    block_cache.c (64 sectors)
    ├─ 512-byte cache entries
    └─ LRU + dirty write-back
```

Both transports register their drives during boot; storage is optional, so a machine
with no disk still reaches the shell (`make storage-absent-test`). `make storage-test`
boots the ATA path on `pc` and the AHCI path on `q35`, reads and writes fixture
sectors (including transfers above the 256-sector command limit), checks the block
cache, and verifies on the host that the read-only fixture region is unchanged.
Physical disks and storage hotplug are not covered. Btrfs reads are tested by
`make btrfs-test`; writable metadata, data, and crash recovery are tested by the
S2–S4 gates against disposable NovaT-extended fixtures, not physical media.

### 9.2 Character Devices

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

#### 9.2.1 /dev/random & /dev/urandom

- DevFS has a 256-byte XOR pool, a simple entropy counter, and an LFSR-based
  pseudo-random generator. Timer, keyboard, and mouse collection hooks exist.
- The random-device implementation is experimental and must not be treated as a
  cryptographically secure random-number generator.
- `/dev/random` returns zero bytes when its simple entropy estimate is below the
  threshold; it does not block the task waiting for entropy.
- Random-device behavior is not covered by the release tests.

#### 9.2.2 /dev/tty0-3 (Virtual Terminals)

- Four VT slots and the `devfs_tty_switch()`/`devfs_tty_get_active()` helpers are
  implemented.
- The PS/2 keyboard driver is verified end-to-end by `make interrupt-test`; a
  boot-protocol USB HID keyboard is verified by `make usb-test`. `usbhid.c`
  translates the 8-byte boot report and injects characters into the same key ring
  through `keyboard_inject_char()`, and `keyboard_available()` calls a registered
  poll hook so the shell drains xHCI events without a separate USB task or IRQ
  path. Keyboard-driven VT switching is not wired up or tested.

### 9.3 Framebuffer

```bash
┌───────────────────────────────────────────────┐
│ framebuffer.c / console.c                     │
│ Linear framebuffer from boot_params_t.fb      │
│ VBE (BIOS) or GOP (UEFI), 15/16/24/32 bpp     │
│ Mapped uncached; write/read self-test at boot │
│ VGA text mode 80x25 remains the fallback      │
│ Formatting: d/i, u, x/X, p, s, c, %%          │
│ Front page display with NovaT branding        │
└───────────────────────────────────────────────┘
```

### 9.4 PCI Enumeration

`kernel/drivers/pci.c` contains PCI enumeration and configuration-space helpers.
ACPI tables are parsed by `kernel/drivers/acpi.c` during normal boot
(`acpi_init()`). `make platform-test` boots the `pc` and `q35` profiles and asserts
the host bridge, VGA device, and an injected `pci-testdev`; `make acpi-test`
validates the parser against host-side synthetic and malformed tables.

NVMe is a PCI probe stub with no I/O path. `kernel/drivers/xhci.c` resets and
starts the xHCI controller, runs polled command and event rings, and enumerates
root-port devices and hub children. `kernel/drivers/usbhid.c` handles
report-protocol keyboard input; `kernel/drivers/usbmsc.c` provides BOT/SCSI mass
storage. `make usb-test` verifies keyboard input, storage I/O, and hotplug on
QEMU `q35`. Physical and non-`q35` USB controllers are unverified. There is no
i915 or HDA driver in the current source tree.

### 9.5 TPM 2.0 and Measured Boot

`kernel/drivers/tpm.c` consumes the TPM2 information parsed from ACPI. It supports
the TIS FIFO and CRB command transports, mapping their registers as uncached MMIO.
The implemented TPM2 operations are SHA-256 `PCR_Read`, `PCR_Extend`, and
`GetRandom`. TPM initialization is optional: absent or unsupported hardware emits
`[tpm] disabled` and does not prevent boot. `make tpm-test` exercises no-device
handling and TIS/CRB commands with `swtpm`.

Measured boot is implemented on the UEFI path. Before `ExitBootServices`, the
loader uses the firmware TCG2 protocol to measure the authenticated kernel image
into PCR 4, then copies the bounded firmware event log into loader-owned memory
below 4 GiB. Boot-contract v3 carries the log address, size, and format. The kernel
validates the Spec ID and Event2 records, finds the loader's kernel-image digest,
extends that digest into PCR 8, and appends the kernel handoff event. After MemFS
registration, it publishes a read-only text report at
`/sys/kernel/measured-boot/log` and writes the report to serial; the shell can
display it with `cat`.

`make measured-boot-test` boots OVMF/q35 with a CRB `swtpm` device and checks
firmware → loader → kernel event ordering, the shell dump, and PCR 8
reproducibility across fresh TPM states. BIOS has no EFI TCG2 event log, and
physical firmware/TPM behavior remains unverified. TPM absence is non-fatal, but
without a usable TPM the kernel cannot extend PCR 8.

### 9.6 VM Networking

`kernel/drivers/e1000.c` supports the QEMU Intel 82540EM e1000 profile. The
kernel-side stack in `kernel/net/` polls the device and implements static IPv4
and IPv6 configuration, ARP/NDP, ICMP/ICMPv6, and UDP. `make vm-network-test`
boots `pc` and `q35`, checks optional-NIC handling, gateway/echo behavior, shell
diagnostics, and IPv4 UDP traffic forwarded from the host.

This is a narrow VM networking path, not a general network stack. TCP, DHCP,
DNS, a user socket API, IPv6 gateway connectivity, physical NICs, and other VM
NIC models are not verified.

---

## 10. Key Data Structures

### 10.1 Task State

```c
typedef enum {
    TASK_READY = 0,
    TASK_RUNNING = 1,
    TASK_BLOCKED = 2,
    TASK_EXITING = 3
} task_state_t;
```

### 10.2 Task Control Block (`kernel/include/task/task.h`)

```c
typedef struct task {
    uint32_t pid;              /* Process ID */
    char name[32];             /* Task name */
    task_state_t state;        /* READY, RUNNING, BLOCKED, EXITING */
    uint8_t priority;
    uint32_t time_slice;        /* Present in the structure; not used by scheduler_tick() */
    uint32_t time_used;
    uint8_t ring;               /* 0=kernel, 3=user */
    uint64_t wake_tick;         /* Timer deadline for a blocked task, or zero */
    void* wait_obj;
    struct task* wait_next;
    struct task* parent;
    struct task* first_child;
    struct task* sibling_next;
    int exit_code;
    uint64_t user_stack_top;
    uint64_t user_stack_base;

    context_t syscall_context;  /* Resume state captured at `syscall` entry */
    uint64_t syscall_retval;    /* Return value restored into RAX */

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
    uint32_t uid, gid;          /* Stubs; always 0 */
    uint32_t pending_signals;
    void* signal_handlers[32];
    void* signal_trampoline;
    uint8_t signal_active;
    context_t signal_context;
    struct task* next;
    cap_table_t* cap_table;     /* Pointer; task_create() does not allocate it */
} task_t;
```

### 10.3 Interrupt Frame (`kernel/include/task/task.h`)

```c
typedef struct irq_frame {
    uint64_t r15, r14, r13, r12, r11, r10, r9, r8;
    uint64_t rbp, rdi, rsi, rdx, rcx, rbx, rax;
    uint64_t int_no, err_code;
    uint64_t rip, cs, rflags;
    uint64_t rsp, ss;           /* Hardware-saved in long mode */
} irq_frame_t;
```

The RSP/SS fields are present for same-privilege and privilege-changing events;
kernel task context switches are exercised by `make scheduler-test`.

### 10.4 CPU Context (`kernel/include/task/task.h`)

```c
typedef struct {
    uint64_t r15, r14, r13, r12, r11, r10, r9, r8;
    uint64_t rdi, rsi, rdx, rcx, rbx, rax;
    uint64_t rbp, rsp, rip, rflags;
} context_t;
```

### 10.5 Capability Table (`kernel/include/capability/capability.h`)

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

### 10.6 Page Table (`kernel/include/mm/vmm.h`)

```c
typedef struct {
    uint64_t* pml4;  /* Kernel virtual address of PML4 */
} page_table_t;
```

### 10.7 Synchronization Primitives (`kernel/include/task/sync.h`)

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

### 11.1 Makefile Variables

| Variable | Default | Effect |
| ---------- | --------- | -------- |
| `CROSS_COMPILE` | (empty) | Toolchain prefix override |
| `DEBUG=1` | 0 | `-Og -g` instead of `-O2` |
| `MINIMAL=1` | 0 | Reduced kernel that stops after the front page |
| `EXTRA_MINIMAL_SOURCES` | "" | Extra C files for the minimal build |
| `VMM_DEBUG=1` | 0 | Declared in `toolchain.mk`, but the root Makefile replaces `CFLAGS` afterward, so this define is not currently passed to kernel compilation |
| `USERMODE_TEST=1` | 0 | Boot embedded `hello` in ring 3 (used by `make test`) |
| `MEMORY_TEST=1` | 0 | Boot the allocator/NX/CoW/OOM fault-injection image |
| `SCHEDULER_TEST=1` | 0 | Boot the embedded scheduler stress program |
| `VM_STORAGE=1` | 0 | Mount the optional second raw IDE data volume at `/persist` and launch its valid `/persist/init` |
| `VM_STORAGE_TEST=1` | 0 | Add G12 persistence and recovery assertions for `make vm-storage-test` |
| `VM_TIME_TEST=1` | 0 | Add the G13 clock self-test task for `make vm-time-test` |
| `VM_TIME_TEST_RTC_FAULT=1` | 0 | Simulate unavailable RTC input for the G13 fallback image |
| `NET_TEST=1` | 0 | Add G14 e1000 networking self-test for `make vm-network-test` |
| `INTERRUPT_TEST=1` | 0 | Add boot-time exception and spurious-IRQ self-tests |
| `INTERRUPT_STRESS_SECONDS` | 60 | Timer-stress window for `make interrupt-test` |
| `STORAGE_TEST=1` | 0 | Boot the storage fixture self-test |
| `STORAGE_ABSENT=1` | 0 | Skip ATA/AHCI probing and require a diskless boot |
| `SMOKE_MEMORY` | 128M | Guest memory size for smoke tests |
| `UEFI_TEST_STALE_KEY=1` | 0 | Fault-inject the first stale `ExitBootServices` key |
| `UEFI_TEST_MAP_FAULT` | 0 | Loader fault knob for `make uefi-map-test` (1 malformed descriptor, 2 uncovered kernel, 3 map mutation) |
| `OVMF` | `/usr/share/qemu/OVMF.fd` | OVMF firmware path |
| `UEFI_IMAGE_BASE` | 0x1000000 | UEFI loader PE load address (must stay above `__kernel_end`) |

### 11.2 Targets

```bash
make              # Build kernel + os.img
make user         # Build standalone user programs via user_prog/Makefile
make user_progs   # Build the embedded user objects (hello/mtest/stest) used by the kernel image
make test         # Ring-3 hello, fork/CoW, demand paging, pipe, signal, and shell assertions
make run          # QEMU framebuffer
make run-serial   # QEMU + serial log
make debug        # QEMU paused for GDB (port 1234)
make smoke-test   # Clean build + bounded QEMU run reaching [shell] ready within 60s
make bootloader-test   # BIOS bootloader edge-case tests
make acpi-test         # Host-side ACPI parser fixtures
make platform-test     # ACPI/PCI discovery on pc and q35
make interrupt-test    # Exception, spurious-IRQ, timer and keyboard self-tests
make memory-test       # Allocator, NX/W^X and controlled-OOM fault injection
make scheduler-test    # Timer preemption, wakeups and a 60 s stress run
make storage-test      # pc ATA PIO/DMA + q35 AHCI + block cache
make storage-absent-test # Diskless boot must still reach the shell
make vm-lifecycle-test # Guest reboot/shutdown and optional-device fallback
make vm-storage-test   # G12 persistent /persist data volume and recovery
make uefi-image        # Build UEFI removable-media image
make uefi-smoke-test   # Boot UEFI image under OVMF
make uefi-map-test     # Fault-injected UEFI loader rejection/recovery
make tpm-test          # TPM 2.0 TIS/CRB PCR and GetRandom checks with swtpm
make measured-boot-test # UEFI firmware/loader/kernel event log and PCR 8 gate
make vm-time-test      # RTC wall clock, monotonic time, and invalid-RTC fallback
make vm-network-test   # e1000, ARP/ICMP gateway, host-forwarded UDP echo
make check             # Run the full active gate matrix (CHECK_TARGETS for a subset)
make toolchain-lock-check # Verify toolchain.lock against the environment
make versions          # Record commit/toolchain provenance in build/log/versions.txt
make headers-check     # Verify local C/C-header includes resolve in the current layout
```

`make vm-lifecycle-test` and `make vm-storage-test` are CI jobs (G11 and G12),
and `make check` runs the full local gate matrix in one command. The complete CI
mapping and host-dependent coverage are maintained in
[ROADMAP.md](./ROADMAP.md#ci-test-coverage-mapping).

### 11.3 Embedded Hello ELF Flow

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

### 11.4 Cross-Compiler

- The root Makefile uses host GCC/binutils by default; `CROSS_COMPILE` can select an
  alternate toolchain prefix.
- NASM is required from `PATH`; QEMU is optional for building and required for smoke tests.

### 11.5 Key Source Files

`.c/.h` below denotes the implementation plus its public header under
`kernel/include/` (for example `task/task.c` + `include/task/task.h`).

```bash
kernel/
├── arch/x86_64/kernel_entry.asm  64-bit entry point
├── arch/x86_64/gdt.c/.h/.asm     Global Descriptor Table
├── arch/x86_64/idt.c/.h/.asm     Interrupt Descriptor Table
├── arch/x86_64/pic.c/.h          PIC remap + interrupt control
├── arch/x86_64/apic.c/.h         Local APIC, EOI and timer calibration
├── arch/x86_64/tss.c/.h          Task State Segment
├── arch/x86_64/syscall.c/.h/.asm System call interface
├── boot/boot_contract.h          Bootloader-kernel contract
├── boot/measured_boot.c          Kernel PCR extension and event-log publication
├── boot/tcg2_eventlog.h          Bounded TCG2 Spec ID/Event2 parser
├── init/kernel.c                 Main kernel init (kmain_init)
├── mm/paging.c                   Page frame allocator
├── mm/heap.c                     Kernel heap allocator
├── mm/vmm.c                      Virtual memory manager
├── mm/cow.c/.h                   Copy-on-write
├── mm/oom_handler.c/.h           Frame-pressure policy
├── mm/memtest.c/.h               MEMORY_TEST fault-injection suite
├── task/task.c/.h                Task management + scheduler
├── task/signal.c/.h              Signal framework
├── task/sync.c/.h                Synchronization primitives
├── task/ipc.c/.h                 Message queues / IPC
├── task/pipe.c/.h                Pipe IPC
├── task/schedtest.c/.h           SCHEDULER_TEST stress program
├── ipc/capability.c              Capability operations
├── ipc/message.c/.h              IPC message structures
├── ipc/endpoint.c/.h             Endpoint objects
├── ipc/portal.c/.h               Portal IPC
├── fs/vfs.c                      Virtual filesystem (header in include/fs/)
├── fs/devfs.c                    Device filesystem (header in include/fs/)
├── fs/btrfs/btrfs.c              Btrfs superblock/inode lookup (header in include/fs/)
├── fs/btrfs/btrfs_tree.c         B-tree navigation (header in include/fs/)
├── fs/btrfs/btrfs_trans.c        S1 block-level redo journal (header in include/fs/)
├── drivers/pci.c                 PCI enumeration (header in include/drivers/)
├── drivers/acpi.c                ACPI table parser
├── drivers/tpm.c                 TPM 2.0 TIS/CRB command transport and PCR/RNG operations
├── drivers/nvme.c                NVMe probe stub; no I/O path
├── drivers/ata.c                 ATA PIO and bus-master DMA driver
├── drivers/ahci.c                AHCI (SATA) driver for the q35 profile
├── drivers/block.c               Block device layer
├── drivers/block_cache.c         64-entry write-back LRU block cache
├── drivers/storagetest.c         STORAGE_TEST=1 fixture self-test
├── drivers/xhci.c                xHCI bring-up, rings, port reset, enumeration, HID endpoints
├── drivers/usbhid.c              HID boot-report parsing and keyboard injection
├── drivers/usbtest.c             USB_TEST=1 controller/HID self-test
├── drivers/console.c             VGA text mode
├── drivers/framebuffer.c         Framebuffer support
├── drivers/keyboard.c            PS/2 keyboard handler
├── drivers/serial.c              COM1 serial port
├── drivers/timer.c               PIT/LAPIC timer driver
├── drivers/rtc.c                 CMOS/MC146818 RTC reader and Unix conversion
├── drivers/time.c                Monotonic clock, RTC wall-clock anchor, UTC formatting
├── drivers/timetest.c            VM_TIME_TEST=1 clock self-test
├── include/boot/measured_boot.h  Measured-boot initialization interface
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
├── Makefile                    Builds standalone binaries; only a curated subset is packaged into os.img
├── hello.c                     Example user program (embedded into kernel image)
├── fibonacci.c                 Example user program
├── test.c                      Example user program
└── ...                         More user programs
```

---

## 12. Debugging

### 12.1 GDB (via `make debug`)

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

### 12.2 Serial Logging

- `make run-serial` → output to `build/log/serial.log`
- COM1 (0x3F8) carries kernel logging and a few early assembly markers
- `kernel_entry.asm` writes `K` on entry and `EXC` from its default exception stub;
  `debug_phase()` emits `[INFO] BOOT_PHASE: <phase>` lines

### 12.3 Debug Features

- **Boot-phase log** — `debug_phase()` records named boot phases; the optional
  pause/continue hooks let a test stop at a phase.
- **Debug level API** — `debug_set_level()`/`debug_get_level()` control the kernel
  logging threshold.
- **KGDB** — Initialized during scheduler bootstrap; remote GDB interaction is not
  covered by the QEMU release tests.

### 12.4 QEMU Debug Flags

```bash
qemu-system-x86_64 -d int,cpu_reset -no-reboot ...
```

### 12.5 .gdbinit

Pre-configured: `gdb build/kernel.elf` auto-connects, sets breakpoints at `scheduler_start` and `scheduler_bootstrap`.

---

## 13. Known Limitations

See [STATUS_MATRIX.md](./STATUS_MATRIX.md#what-the-tests-do-not-establish) for the current verified/unverified boundary and known limitations.

---

## 14. Security Testing Matrix

See [ROADMAP.md](./ROADMAP.md#security-testing-matrix) for active and planned
security gates, and [STATUS_MATRIX.md](./STATUS_MATRIX.md) for the evidence and
current verified/unverified boundary. The T3 decision records the supported
guest's security boundary, explicit non-protections, and out-of-scope features
in [reference/SECURITY_MODEL.md](./reference/SECURITY_MODEL.md).

**Security principles:** Fail-safe defaults, principle of least privilege, explicit resource tracking, and graceful degradation. CI runs a defined subset of the QEMU/TCG gates; active local and host-dependent gates are not all CI jobs. Use the roadmap for gate coverage and the status matrix for current evidence.

---

## 15. Crash Recovery Plan

See [ROADMAP.md](./ROADMAP.md#crash-recovery-plan) for crash recovery planning.

---

## 16. CI Test Coverage Mapping

See [ROADMAP.md](./ROADMAP.md#ci-test-coverage-mapping) for CI job-to-gate mappings.

---

## 17. Deferred Features Tracking

See [ROADMAP.md](./ROADMAP.md#deferred-features-tracking) for features deferred beyond current release scope.

---

## 18. Change Advisory and Rollback Process

See [ROADMAP.md](./ROADMAP.md#change-advisory-and-rollback-process) for change management:

### 18.1 When Changes Require Documentation

1. **Feature gates that modify user-visible behavior:** Storage writes, secure boot enrollment, measured boot PCR logging
2. **Security-critical code paths:** Memory safety checks, privilege escalation guards, interrupt handler modifications
3. **Hardware compatibility additions/removals:** New platform support, driver deprecation notices

### 18.2 Rollback Strategies

| Scenario | Rollback Action | Verification |
| ---------- | ----------------- | --------------- |
| Storage write fails G6 | Revert to read-only Btrfs; mark disk as degraded | Read verification, checksum validation |
| Secure Boot key compromise | Rotate keys in setup mode; regenerate signatures | Boot unsigned kernel rejected, new signature accepted |
| TPM driver regression | Disable T1, continue boot with warning | Serial shows `[tpm] disabled` marker |
| Measured-boot regression | Keep TPM initialization optional; revert the failing UEFI log handoff/report path | `make measured-boot-test` verifies event order, PCR 8, and shell output |
| USB hotplug causes instability | Revert to polled-only mode, disable IRQ paths | `make usb-test` still passes with `-nodefaults` |

### 18.3 Change Notification Protocol

- Update [docs/ROADMAP.md](./ROADMAP.md) revision history with date and impact summary
- Modify release notes in `RELEASE.md` (when created) or commit message
- Tag affected build artifacts with changelog hash if CI integration exists

---

## 19. Revision History

| Date | Changes |
| ---------- | ------- |
| 2026-12-09 | Linked the T3 decision ([reference/SECURITY_MODEL.md](./reference/SECURITY_MODEL.md)) from the security section: offline, single-user, trusted-console model; ring 0/ring 3 isolation is a robustness boundary; host, console, disks, OVMF state, and TPM are outside the guest boundary; no identity, permission enforcement, secret storage, or attestation is claimed. |
| 2026-12-08 | Synced the boot flow and subsystem descriptions with G12/G13/G14: optional `/persist` data-volume mount and init launch, RTC-backed time, and the polled e1000 network stack; corrected current Btrfs, USB, and packaged-user-program coverage claims and listed the active local VM gates. |
| 2026-12-08 | Documented the P5/G13 guest clock: CMOS RTC wall-clock anchoring, tick-based monotonic time, `CLOCK_REALTIME` failure without an RTC, the `date`/`timecheck` interface, and the `make vm-time-test` gate; added the boot step, `vmtime` task, and source-map entries. |
| 2026-12-06 | Documented the T1 TPM TIS/CRB driver, UEFI T2 measured-boot flow and G8b/G9 gates; corrected the boot sequence, source map, and UEFI/physical verification boundaries. |
| 2026-11-28 | Synced with ROADMAP.md and STATUS_MATRIX.md: added Security Testing Matrix section, Crash Recovery Plan, CI Test Coverage Mapping table, Deferred Features Tracking table, Change Advisory and Rollback Process sections, expanded Known Limitations to reference S4 durability status and security deferred items (T0-T2), documenting sync with ROADMAP.md changes |
| 2026-11-26 | Documented K2b phase 2: boot-protocol HID keyboard setup (boot-mode request, interrupt-IN endpoint, polled transfer), report translation into the shared keyboard ring, the keyboard poll hook, `make usb-test` key injection, and the remaining report-protocol/hub/mass-storage limitation. Also documented the kernel-task stack-alignment fix. |
| 2026-11-25 | Documented K2b phase 0 & 1:  xHCI PCI probe (boot step, driver source map, and the explicit no-enumeration limitation) and removed the stale Rust xHCI stub from the source map. xHCI controller reset/start, polled command and event rings, root-port reset, descriptor-based enumeration and `SET_CONFIGURATION`, the operational-base port addressing, and the remaining no-HID/no-mass-storage limitation. |
| 2026-11-24 | Corrected the source map and header paths (APIC source, Btrfs headers under `include/fs`, MemFS in `vfs.c`), the 4 MiB heap/`HEAP_START` address, IST2/NMI and LAPIC timer-vector documentation, the boot sequence (framebuffer, ACPI/PCI, LAPIC, IRQ1 unmask), the stale IRQ1-masked and PCI/ACPI-untested claims, the Btrfs node-cache description, the task/syscall fields and public header paths, and the build-variable/target lists; also removed the stray code fence around the PCI paragraph. |
| 2026-11-23 | Documented the K2a storage path: ATA PIO/bus-master DMA and the AHCI driver, a context-based block layer with range checks, the block cache's dirty-write-back and failed-writeback retention, optional-storage boot, and the `make storage-test` fixture/cache coverage; corrected the init sequence and driver status. |
| 2026-11-16 | Documented firmware-backed reservations, address-space reclamation, bounded stack demand paging, and six-argument mmap integration coverage. |
| 2026-11-15 | Documented the `make test` evidence for fork/CoW, demand paging, ring-3 signal delivery/return, and pipe transfer; separated those results from unverified Btrfs and hardware paths. Then audited architecture claims against the current source; corrected the boot sequence, syscall return path/ABI and argument-forwarding limitation, scheduler policy, task privilege levels, memory limits, page-fault behavior, driver status, and source paths. |
| 2026-11-09 | Added the source-tree map and documented the boot contract, public-header layout, and kernel/debug sources. |
| 2026-09-04 | Expanded the initial architecture reference with interrupt, scheduler, memory, filesystem, IPC, driver, and debugging sections; several early scheduler and hardware claims were corrected in the 2026-11-15 audit. |
| 2026-09-02 | Initial architecture documentation |
