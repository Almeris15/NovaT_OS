# NovaT OS - Phase 4 Implementation Status

## 🎉 Recently Implemented Features

### Quick Wins (COMPLETED)

#### 1. Serial Port Driver ✅
**Files:** `kernel/serial.c`, `kernel/serial.h`
- COM1 port (0x3F8) initialization at 38400 baud
- `serial_putc()`, `serial_puts()`, `serial_printf()` functions
- Formatted output with %d, %x, %s, %c support
- Enables debugging without cluttering VGA console

**Usage:**
```c
serial_printf("[debug] Task PID=%d running\n", task->pid);
```

#### 2. Panic/Assertion System ✅
**Files:** `kernel/panic.c`, `kernel/panic.h`
- `PANIC(msg)` macro for fatal kernel errors
- `ASSERT(condition)` for runtime validation
- Outputs to both VGA console and serial port
- Displays error location (file:line)
- Halts CPU on failure

**Usage:**
```c
ASSERT(ptr != NULL);  // Runtime check
PANIC("Out of memory");  // Fatal error
```

#### 3. Additional Demo Tasks ✅
**Location:** `kernel/kernel.c`
- Added 2 new tasks (total: 4 concurrent tasks)
  - `counter_task()`: Increments counter every 1000ms
  - `debug_task()`: Serial output every 2000ms
- Demonstrates robust preemptive multitasking
- Each task has different timing to prove scheduler fairness

---

### User Mode & System Calls (COMPLETED)

#### 1. Extended GDT with User Segments ✅
**File:** `kernel/gdt.c`
- Extended from 3 to 5 GDT entries:
  - Entry 0: NULL descriptor
  - Entry 1: Kernel code segment (Ring 0, 64-bit)
  - Entry 2: Kernel data segment (Ring 0)
  - **Entry 3: User code segment (Ring 3, 64-bit)** ← NEW
  - **Entry 4: User data segment (Ring 3)** ← NEW
- Supports privilege level 0 (kernel) and 3 (user)

#### 2. System Call Mechanism ✅
**Files:** `kernel/syscall.c`, `kernel/syscall.h`, `kernel/syscall.asm`

**Features:**
- Uses x86_64 `SYSCALL`/`SYSRET` instructions (fast syscalls)
- MSR configuration:
  - `EFER.SCE`: Enables syscall/sysret
  - `STAR`: Kernel/user CS selectors
  - `LSTAR`: Syscall entry point address
  - `SFMASK`: RFLAGS to clear on syscall
- Assembly entry stub saves/restores registers
- C handler dispatches to syscall implementations

**Implemented Syscalls:**
- `SYS_EXIT (0)`: Terminate task
- `SYS_WRITE (1)`: Write to file descriptor (stdout/stderr → console)
- `SYS_READ (2)`: Read from file descriptor (stub)
- `SYS_GETPID (3)`: Get current task PID
- `SYS_YIELD (4)`: Voluntary context switch

**Usage (from user mode):**
```c
// User code would call:
// syscall(SYS_WRITE, 1, "Hello\n", 6);
```

#### 3. User Mode Support ✅
**Files:** `kernel/usermode.c`, `kernel/usermode.h`
- `enter_usermode(func, stack)`: Transitions from kernel to user mode
  - Sets up user segments (DS/ES/FS/GS = 0x23)
  - Builds iret frame with Ring 3 CS/SS
  - Enables interrupts in user mode
- `task_make_usermode(task)`: Marks task as Ring 3
- Task control block extended with `ring` field

---

### Virtual Memory Manager (COMPLETED)

#### VMM Core Implementation ✅
**Files:** `kernel/vmm.c`, `kernel/vmm.h`

**Features:**
- 4-level page table management:
  - PML4 (Level 4) → PDPT (Level 3) → PD (Level 2) → PT (Level 1)
- Per-task page tables for process isolation
- Kernel mappings (upper half) shared across all tasks

**API Functions:**
- `vmm_init()`: Initialize VMM with current kernel page table
- `vmm_create_page_table()`: Allocate new page table for task
- `vmm_destroy_page_table()`: Free page table and all user pages
- `vmm_map_page(pt, vaddr, paddr, flags)`: Map virtual → physical
- `vmm_unmap_page(pt, vaddr)`: Unmap page
- `vmm_get_physical(pt, vaddr)`: Translate virtual to physical
- `vmm_switch_page_table(pt)`: Load CR3 with new page table
- `vmm_clone_page_table(src)`: Duplicate page table (for fork)

**Page Flags:**
- `PTE_PRESENT`: Page is in memory
- `PTE_WRITE`: Page is writable
- `PTE_USER`: Accessible from Ring 3
- `PTE_ACCESSED`: CPU has read page
- `PTE_DIRTY`: CPU has written page

#### Page Fault Handler ✅
**File:** `kernel/idt.c` (integrated)
- Hooked to exception #14
- Reads CR2 register (faulting address)
- Decodes error code:
  - Bit 0: Present vs not-present fault
  - Bit 1: Read vs write access
  - Bit 2: User vs kernel mode
- Calls `vmm_page_fault_handler()` with fault details
- **Currently panics** (demand paging not yet implemented)

#### Task Integration ✅
**File:** `kernel/task.h`, `kernel/task.c`
- Task control block extended:
  - `uint8_t ring`: Privilege level (0=kernel, 3=user)
  - `void* page_table`: Pointer to task's page table
- New tasks default to:
  - Ring 0 (kernel mode)
  - NULL page table (uses kernel page table)
- Foundation for per-task virtual address spaces

---

## 🔧 Build System Updates

### Updated Files
**File:** `scripts/build.ps1`
- Added compilation steps for:
  - `serial.c` → `serial.o`
  - `panic.c` → `panic.o`
  - `syscall.c` → `syscall.o`
  - `syscall.asm` → `syscall_asm.o`
  - `vmm.c` → `vmm.o`
  - `usermode.c` → `usermode.o`
- Updated linker command to include all new object files

### Build Dependencies
Requires x86_64 cross-compiler toolchain:
- `x86_64-elf-gcc`
- `x86_64-elf-ld`
- `nasm` (for assembly files)

**Installation (MSYS2/Windows):**
```bash
# In MSYS2 terminal
pacman -S mingw-w64-x86_64-gcc
pacman -S nasm

# Build custom cross-compiler or download prebuilt from:
# https://github.com/lordmilko/i686-elf-tools
```

---

## 📊 Current Architecture Status

### Memory Layout
```
+------------------+ 0xFFFFFFFFFFFFFFFF
|  Kernel Space    |  (Shared across all tasks)
|  (Upper Half)    |
+------------------+ 0xFFFF800000000000
|  User Stack      |  (Per-task, grows down)
+------------------+ 0x00007FFFFFFFFFFF
|  User Heap       |  (Per-task, grows up)
|  User Code/Data  |
+------------------+ 0x0000000000000000
```

### Module Organization
```
kernel/
├── boot & init
│   ├── kernel_entry.asm    Entry point from bootloader
│   └── kernel.c            Main kmain() function
├── memory management
│   ├── paging.c/.h         Page frame allocator
│   ├── heap.c/.h           Kernel heap (malloc/free)
│   └── vmm.c/.h            Virtual memory manager (NEW)
├── cpu management
│   ├── gdt.c/.h/.asm       Global Descriptor Table (UPDATED)
│   ├── idt.c/.h/.asm       Interrupt Descriptor Table
│   └── syscall.c/.h/.asm   System call interface (NEW)
├── task management
│   ├── task.c/.h           Task control blocks (UPDATED)
│   ├── sync.c/.h           Mutexes, semaphores
│   └── ipc.c/.h            Message queues
├── drivers
│   ├── console.c/.h        VGA text mode
│   ├── timer.c/.h          PIT timer @ 100 Hz
│   ├── keyboard.c/.h       PS/2 keyboard
│   └── serial.c/.h         COM1 serial port (NEW)
└── utilities
    ├── panic.c/.h          Panic/assert macros (NEW)
    ├── usermode.c/.h       User mode transitions (NEW)
    └── string.h            String utilities (ADDED)
```

---

## 🚀 What's Working

1. ✅ **Bootloader**: 16→32→64 bit transitions, loads kernel
2. ✅ **Memory**: Page frame allocator, heap allocator, VMM
3. ✅ **Interrupts**: IDT with exception/IRQ handlers
4. ✅ **Multitasking**: Preemptive round-robin scheduler
5. ✅ **Synchronization**: Spinlocks, mutexes, semaphores
6. ✅ **IPC**: Message queues
7. ✅ **Drivers**: VGA console, keyboard, timer, serial port
8. ✅ **System Calls**: SYSCALL/SYSRET infrastructure
9. ✅ **Virtual Memory**: Per-task page tables, page fault handler
10. ✅ **User Mode**: Ring 3 support in GDT

---

## 🔜 Next Steps (Phase 4 Remaining)

### 1. Demand Paging (High Priority)
**Goal:** Allocate pages only when accessed (lazy allocation)

**Implementation:**
- Update `vmm_page_fault_handler()` in `kernel/vmm.c`
- On non-present page fault:
  1. Allocate physical frame
  2. Map to faulting virtual address
  3. Zero the page
  4. Return to user code
- Add heap region for user tasks
- Implement stack growth on demand

**Files to modify:**
- `kernel/vmm.c`: Implement demand paging in page fault handler

### 2. Move Tasks to User Mode (High Priority)
**Goal:** Run demo tasks in Ring 3

**Implementation:**
- Create user mode entry wrapper
- Use `enter_usermode()` to launch tasks
- Update scheduler to handle user/kernel stack switching
- Test syscalls from user mode

**Files to modify:**
- `kernel/kernel.c`: Wrap task entry points
- `kernel/task.c`: Update context switch for ring transitions

### 3. Storage Driver (Medium Priority)
**Goal:** Read/write disk sectors

**Implementation:**
- ATA PIO driver (simple, synchronous)
- Block device abstraction
- Partition table parsing (MBR)

**Files to create:**
- `kernel/drivers/ata.c/.h`
- `kernel/block.c/.h`

### 4. Filesystem (Medium Priority)
**Goal:** Persistent file storage

**Implementation:**
- VFS (Virtual Filesystem) layer
- FAT12/16 implementation
- File descriptor table per task
- Basic ops: open(), close(), read(), write()

**Files to create:**
- `kernel/vfs.c/.h`
- `kernel/fs/fat.c/.h`
- `kernel/file.c/.h`

### 5. ELF Loader & Shell (Low Priority)
**Goal:** Load and execute user programs from disk

**Implementation:**
- Parse ELF64 headers
- Load program segments into user space
- Set up entry point
- Simple shell for interaction

**Files to create:**
- `kernel/elf.c/.h`
- User space shell program

---

## 🐛 Known Limitations

1. **No Demand Paging**: Page faults currently panic
2. **No User Programs**: All tasks still in kernel mode
3. **No Persistent Storage**: No filesystem or disk I/O
4. **Busy-Wait Synchronization**: Semaphores don't block properly
5. **No Copy-on-Write**: fork() would be inefficient
6. **No Page Swapping**: Limited to physical RAM

---

## 📚 References

- [OSDev Wiki](https://wiki.osdev.org/) - Comprehensive OS development guide
- [Intel 64 Manual](https://www.intel.com/content/www/us/en/architecture-and-technology/64-ia-32-architectures-software-developer-manual-325462.html) - x86_64 architecture reference
- [SYSCALL/SYSRET](https://www.felixcloutier.com/x86/syscall) - Fast system call instructions
- [Page Tables](https://wiki.osdev.org/Page_Tables) - x86_64 paging structures

---

## 🛠️ How to Build

### Prerequisites
- x86_64 cross-compiler (`x86_64-elf-gcc`)
- NASM assembler
- PowerShell (Windows) or Bash (Linux/Mac)
- QEMU (for testing)

### Build Steps
```powershell
# Clean previous build
.\scripts\clean.ps1

# Build OS image
.\scripts\build.ps1

# Run in QEMU
.\scripts\run.ps1
```

### Expected Output
```
=== NovaT 64-bit Kernel ===
✓ Boot Complete
✓ Long Mode ENABLED
✓ GDT + IDT Active
✓ Paging Allocator Ready
✓ Heap Allocator Ready
✓ Timer @ 100 Hz
✓ Keyboard IRQ1 Ready
[syscall] Initialized syscall interface
[vmm] Initialized virtual memory manager
[Task A] tick
[Task B] pong
[Task C] count=0
[debug] System running, tasks=4
```

### Serial Output (COM1)
QEMU captures serial to stdio:
```bash
qemu-system-x86_64 -drive format=raw,file=build/os.img -serial stdio
```

---

**Status:** Phase 4 partially complete. Core infrastructure for user mode and virtual memory is implemented. Next focus: demand paging and moving tasks to Ring 3.
