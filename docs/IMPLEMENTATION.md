# Implementation Summary: Keyboard, Heap, and Task Management

## What Was Just Added

### 1. **Keyboard Driver** (`kernel/keyboard.c` + `kernel/keyboard.h`)
- PS/2 keyboard controller integration (I/O ports 0x60, 0x64)
- Scan code decoding (US layout, 128-key lookup table)
- Key buffer with ring buffer (256-char capacity)
- IRQ1 handler for keyboard interrupts
- Modifier key support (Shift, Ctrl, Alt)
- Echo to console when keys are pressed
- Functions:
  - `keyboard_init()` - Initialize driver
  - `keyboard_handler()` - IRQ1 interrupt handler
  - `keyboard_getchar()` - Blocking read (waits for input)
  - `keyboard_getchar_nb()` - Non-blocking read

### 2. **Heap Allocator** (`kernel/heap.c` + `kernel/heap.h`)
- First-fit allocation strategy
- 4MB heap at virtual address 0xFFFF800001000000
- Block coalescing to reduce fragmentation
- Functions:
  - `malloc(size)` - Allocate memory
  - `free(ptr)` - Free memory
  - `realloc(ptr, size)` - Resize allocation
  - `heap_stats()` - Get allocator statistics

### 3. **Task/Process Management** (`kernel/task.c` + `kernel/task.h`)
- Task Control Block (TCB) with process state
- 8KB kernel stack per task
- CPU context saving (all 16 x86_64 registers + flags)
- Task states: READY, RUNNING, BLOCKED, EXITING
- Priority-based scheduling (0-255)
- Linked list task management
- Functions:
  - `task_create(name)` - Create new task
  - `task_set_entry(task, entry_func)` - Set task entry point
  - `task_get(pid)` - Find task by PID
  - `task_set_state(task, state)` - Change task state
  - `task_next_ready()` - Get next ready task (scheduler)
  - `task_delete(pid)` - Destroy task
  - `task_list_all()` - Debug: list all tasks

### 4. **Console Printf** (Enhanced `kernel/console.c`)
- Added `console_printf()` with format specifiers:
  - `%d` - Signed decimal
  - `%u` - Unsigned decimal
  - `%x/%X` - Hex (lowercase/uppercase)
  - `%s` - String
  - `%c` - Character
  - `%%` - Literal percent

### 5. **Build System Updates** (`scripts/build.ps1`)
- Added compilation for `heap.c`
- Added compilation for `keyboard.c`
- Added compilation for `task.c`
- Updated linker to include all new object files

### 6. **IDT Integration** (`kernel/idt.h` - NEW)
- New header file for IDT declarations
- Exports `idt_install_irq(irq_num, handler_func)`
- Keyboard handler registered at IRQ1

### 7. **Kernel Initialization** (Updated `kernel/kernel.c`)
- Initialize heap allocator early in boot
- Initialize keyboard driver
- Register keyboard handler to IRQ1
- Added interactive keyboard test (reads 10 chars or until Enter)
- Display on console with colored output

## Architecture

```
KERNEL BOOT SEQUENCE:
  1. boot.asm  -> long mode transition, paging setup
  2. kernel_entry.asm -> install GDT/IDT, call kmain
  3. kmain() (kernel.c)
     ├── console_init()
     ├── paging_init_allocator()      // Page frame tracking
     ├── heap_init()                   // Heap allocator (NEW)
     ├── keyboard_init()               // Keyboard state (NEW)
     ├── timer_init()                  // PIT interrupt @ 100Hz
     ├── idt_install_irq(1, keyboard_handler)  // Connect IRQ1 (NEW)
     ├── timer_sleep_ms(3000)          // Wait 3 seconds
     ├── Keyboard input test           // Read user input (NEW)
     └── Halt in infinite loop
```

## Memory Layout

```
Virtual Address Space (64-bit):
  0x0000000000000000 - 0x0000000000100000 : Identity-mapped kernel
  0xFFFF800000000000 - 0xFFFF800000001000 : Page tables (4KB)
  0xFFFF800000001000 - 0xFFFF800001000000 : Page frame bitmap (16MB)
  0xFFFF800001000000 - 0xFFFF800005000000 : Heap (4MB) [NEW]
  0xFFFFFFFFFFFF0000 - ... : Kernel stack
```

## IRQ Routing

```
IRQ0  -> timer_handler()  (100 Hz PIT)
IRQ1  -> keyboard_handler()  (PS/2 keyboard) [NEW]
IRQ2  -> (reserved)
...
```

## Testing

When you run the kernel (with x86_64-elf-gcc compiled):

1. Boot screen shows initialization messages
2. After 3-second delay, kernel asks for keyboard input
3. Type up to 10 characters - each keystroke echoes to screen
4. Press Enter to finish
5. Kernel displays what you typed
6. Halts

## Compilation Status

**Bootloader:** ✅ Compiles successfully
**Kernel:** ⏳ Requires x86_64-elf-gcc/ld (MSYS2 build in progress)

Once x86_64-elf-gcc is available, run:
```powershell
cd c:\Users\pierr\OneDrive\Documents\GitHub\NovaT_OS
.\scripts\build.ps1
.\scripts\run.ps1
```

## Next Steps (When Scheduler is Needed)

1. **Context Switching**
   - Save/restore CPU context (TSS or manual)
   - Task switch in timer interrupt
   - Update current_task pointer

2. **Scheduler Integration**
   - Call `task_next_ready()` in timer handler
   - Implement round-robin or priority-based scheduling
   - Handle time slices

3. **Synchronization**
   - Mutexes for shared resources
   - Semaphores for IPC
   - Spinlocks for atomic operations

4. **Process Creation**
   - System call interface
   - Load user-space binaries (future: filesystem)
   - Memory protection (separate page tables per task)
