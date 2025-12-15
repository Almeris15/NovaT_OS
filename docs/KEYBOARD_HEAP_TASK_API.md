# API Reference: New Kernel Modules

## Keyboard Driver (`keyboard.h`)

```c
#include "keyboard.h"

// Initialize the driver (called once at boot)
void keyboard_init(void);

// Check if a key is available (non-blocking)
uint8_t keyboard_available(void);

// Get next key, waits if none available
char keyboard_getchar(void);

// Get next key without waiting, returns 0 if none
char keyboard_getchar_nb(void);
```

**Example Usage:**
```c
keyboard_init();
char ch = keyboard_getchar();    // Blocks until key pressed
console_putchar(ch);             // Echo to screen
```

## Heap Allocator (`heap.h`)

```c
#include "heap.h"

// Initialize heap (called once at boot)
void heap_init(void);

// Allocate size bytes, returns pointer or NULL
void* malloc(uint32_t size);

// Free previously allocated block
void free(void* ptr);

// Resize existing block
void* realloc(void* ptr, uint32_t size);

// Get heap statistics
void heap_stats(void);
```

**Example Usage:**
```c
heap_init();
task_t* task = (task_t*)malloc(sizeof(task_t));
if (task) {
    // Use task
    free(task);
}
```

## Task Management (`task.h`)

```c
#include "task.h"

// Task states
typedef enum {
    TASK_READY = 0,
    TASK_RUNNING = 1,
    TASK_BLOCKED = 2,
    TASK_EXITING = 3
} task_state_t;

// CPU context (for context switching)
typedef struct {
    uint64_t r15, r14, r13, r12, r11, r10, r9, r8;
    uint64_t rdi, rsi, rdx, rcx, rbx, rax;
    uint64_t rbp, rsp, rip, rflags;
} context_t;

// Task Control Block
typedef struct task {
    uint32_t pid;              // Process ID
    char name[32];             // Task name
    task_state_t state;        // Current state
    uint8_t priority;          // 0-255, higher = more important
    uint32_t time_slice;       // Time slice in ms
    uint32_t time_used;        // CPU time in ticks
    context_t context;         // CPU registers for switching
    uint8_t* stack;            // 8KB kernel stack
    uint32_t stack_size;       // Stack size
    struct task* next;         // Linked list
} task_t;

// Create a new task
task_t* task_create(const char* name);

// Set task entry point (function to run)
void task_set_entry(task_t* task, void (*entry)(void));

// Find task by PID
task_t* task_get(uint32_t pid);

// Change task state
void task_set_state(task_t* task, task_state_t state);

// Get currently running task
task_t* task_current(void);

// Set currently running task
void task_set_current(task_t* task);

// Get next ready task (for scheduler)
task_t* task_next_ready(void);

// Delete task
void task_delete(uint32_t pid);

// Debug: print task info
void task_print_info(task_t* task);

// Debug: list all tasks
void task_list_all(void);
```

**Example Usage:**
```c
// Create a task that prints a message
void my_task_func(void) {
    console_write("Task running!\n");
}

task_t* task = task_create("MyTask");
task_set_entry(task, my_task_func);
task_set_state(task, TASK_READY);

// Later: run scheduler
task_t* next = task_next_ready();
if (next) {
    task_set_current(next);
    // TODO: context switch via context.rip
}
```

## Console Printf (`console.h`)

```c
#include "console.h"

// Printf-like function for formatting output
void console_printf(const char* fmt, ...);
```

**Format Specifiers:**
- `%d` - Signed 32-bit integer
- `%u` - Unsigned 32-bit integer
- `%x` - Hexadecimal (lowercase, 0x prefix)
- `%X` - Hexadecimal (uppercase, 0x prefix)
- `%s` - Null-terminated string
- `%c` - Single character
- `%%` - Literal percent sign

**Example Usage:**
```c
int x = 42;
console_printf("The answer is %d\n", x);
console_printf("Address: 0x%016X\n", (uint64_t)ptr);
console_printf("Name: %s\n", "NovaT");
```

## IDT Integration (`idt.h`)

```c
#include "idt.h"

// Install an IRQ handler
void idt_install_irq(int irq, void (*handler)(void));
```

**Example Usage:**
```c
// In kmain():
idt_install_irq(1, keyboard_handler);  // IRQ1 for keyboard
idt_install_irq(0, timer_handler);     // IRQ0 for timer
```

## Integration Example (kmain)

```c
void kmain(void) {
    console_init();
    paging_init_allocator();
    heap_init();              // NEW: Initialize heap
    keyboard_init();          // NEW: Initialize keyboard
    timer_init();
    
    // NEW: Install keyboard interrupt handler
    idt_install_irq(1, keyboard_handler);
    
    console_write("Ready for input!\n");
    
    // NEW: Create first task
    task_t* idle = task_create("IDLE");
    task_set_entry(idle, idle_task_func);
    task_set_state(idle, TASK_READY);
    
    // NEW: Read keyboard input
    while (1) {
        char ch = keyboard_getchar_nb();
        if (ch) {
            console_printf("Got: %c\n", ch);
        }
    }
}
```

## Memory Allocations

- **Heap:** 4MB @ 0xFFFF800001000000 (virtual)
- **Page Frame Allocator:** Tracks 256MB (1MB-256MB physical)
- **Task Stack:** 8KB per task (allocated from heap)
- **Key Buffer:** 256 bytes (global in keyboard.c)
- **Task List:** Linked via task->next pointers

## Interrupt Vectors

| IRQ | Handler | Source |
|-----|---------|--------|
| 0 | timer_handler | PIT timer @ 100 Hz |
| 1 | keyboard_handler | PS/2 keyboard [NEW] |
| 2-15 | default_irq_handler | Reserved |

## File Locations

- `kernel/keyboard.c` - Keyboard driver implementation
- `kernel/keyboard.h` - Keyboard API
- `kernel/heap.c` - Heap allocator implementation
- `kernel/heap.h` - Heap API
- `kernel/task.c` - Task management implementation
- `kernel/task.h` - Task API
- `kernel/idt.h` - IDT declarations
- `kernel/console.c` - Updated with printf
- `kernel/console.h` - Updated with printf
- `scripts/build.ps1` - Updated with new compilations
