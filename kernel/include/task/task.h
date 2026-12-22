#ifndef _TASK_H
#define _TASK_H

#include <stdint.h>
#include <capability/capability.h>
#include <mm/vma.h>

/* User segment selectors (GDT entries: user code = index 3, user data = index 4) */
#define USER_CS_SELECTOR 0x1B
#define USER_SS_SELECTOR 0x23

/* Task states */
typedef enum {
    TASK_READY = 0,
    TASK_RUNNING = 1,
    TASK_BLOCKED = 2,
    TASK_EXITING = 3
} task_state_t;

/* Interrupt frame saved by IRQ stubs.
 * Stack layout after irq_common pushes (rsp points to first saved reg):
 *   [rsp+0]  = r15  (pushed last, lowest address)
 *   [rsp+8]  = r14
 *   ...
 *   [rsp+112]= rax  (pushed first, highest address)
 *   [rsp+120]= int_no
 *   [rsp+128]= err_code
 *   [rsp+136]= rip
 *   [rsp+144]= cs
 *   [rsp+152]= rflags
 *   [rsp+160]= rsp
 *   [rsp+168]= ss
 * This struct mirrors that layout so frame->r15 reads [rsp+0], etc.
 */
typedef struct irq_frame {
    uint64_t r15;     // 0
    uint64_t r14;     // 8
    uint64_t r13;     // 16
    uint64_t r12;     // 24
    uint64_t r11;     // 32
    uint64_t r10;     // 40
    uint64_t r9;      // 48
    uint64_t r8;      // 56
    uint64_t rbp;     // 64
    uint64_t rdi;     // 72
    uint64_t rsi;     // 80
    uint64_t rdx;     // 88
    uint64_t rcx;     // 96
    uint64_t rbx;     // 104
    uint64_t rax;     // 112
    uint64_t int_no;  // 120
    uint64_t err_code;// 128
    uint64_t rip;     // 136
    uint64_t cs;      // 144
    uint64_t rflags;  // 152
    uint64_t rsp;     // 160
    uint64_t ss;      // 168
} irq_frame_t;

/* CPU register context for task switching */
typedef struct {
    uint64_t r15;
    uint64_t r14;
    uint64_t r13;
    uint64_t r12;
    uint64_t r11;
    uint64_t r10;
    uint64_t r9;
    uint64_t r8;
    uint64_t rdi;
    uint64_t rsi;
    uint64_t rdx;
    uint64_t rcx;
    uint64_t rbx;
    uint64_t rax;
    uint64_t rbp;
    uint64_t rsp;
    uint64_t rip;
    uint64_t rflags;
} context_t;

/* Task Control Block */
typedef struct task {
    uint32_t pid;              /* Process ID */
    char name[32];             /* Task name */
    task_state_t state;        /* Current state (READY/RUNNING/BLOCKED/EXITING) */
    uint8_t priority;          /* Priority for scheduling (0-255) */
    uint32_t time_slice;       /* Time slice in milliseconds */
    uint32_t time_used;        /* CPU time used in ticks */
    uint8_t ring;              /* Privilege level: 0=kernel, 3=user */
    uint64_t wake_tick;        /* When to wake if sleeping (timer ticks) */
    void* wait_obj;            /* Object this task is blocked on (e.g., semaphore) */
    struct task* wait_next;    /* Next task in a wait queue */
    struct task* parent;       /* Parent task (for process hierarchy) */
    struct task* first_child;  /* Head of singly-linked child list */
    struct task* sibling_next; /* Next sibling in parent's child list */
    int exit_code;             /* Exit status code when EXITING */
    uint64_t user_stack_top;   /* User-mode stack top address */
    uint64_t user_stack_base;  /* User-mode stack base (lowest address) */
    vma_table_t vmas;          /* Per-task mmap region policy table */

    /* User resume context captured at `syscall` entry. A ring-3 task that
     * yields or blocks inside a syscall is resumed at the instruction after
     * the syscall with syscall_retval in RAX. */
    context_t syscall_context;
    uint64_t syscall_retval;
    /* Set by exec when a new user image has been staged for this task. A
     * kernel-mode caller (the shell) enters it through the scheduler on the
     * next yield; a user-mode caller is redirected on syscall return. */
    int pending_user_entry;
    /* A shell-originated exec reuses the shell task as a user image. On exit,
     * restart the kernel shell entry on its existing kernel stack. */
    int return_to_shell;
    int pending_kernel_entry;
    void* shell_page_table;
    
    /* Process group and session for job control */
    uint32_t pgid;             /* Process Group ID */
    uint32_t sid;              /* Session ID */
    int tty_fd;                /* Controlling terminal fd (-1 if none) */
    int service_log_fd;        /* /persist/log/<name>.log for service tasks (-1 if none) */
    struct task* process_group_next; /* Next task in same process group */
    struct task* session_next;       /* Next task in same session */
    
    context_t context;         /* CPU register state for context switching */
    uint8_t* stack;            /* Kernel stack pointer */
    uint32_t stack_size;       /* Stack size in bytes */
    void* page_table;          /* Virtual memory page table (vmm.h type) */

    /* musl port fields: program break, TLS base, thread ID */
    uint64_t brk_base;         /* Heap base for sys_brk (set at exec) */
    uint64_t brk_current;      /* Current program break */
    uint64_t fs_base;          /* FS base for TLS (arch_prctl ARCH_SET_FS) */
    int* tid_address;          /* set_tid_address pointer (musl TID) */
    uint32_t uid;              /* User ID (stub, always 0) */
    uint32_t gid;              /* Group ID (stub, always 0) */
    
    uint32_t pending_signals;  /* Bitmask of pending signals */
    void* signal_handlers[32]; /* Signal handler pointers (sighandler_t) */
    void* signal_trampoline;   /* User-space signal-return trampoline */
    uint8_t signal_active;     /* A user signal handler is currently running */
    context_t signal_context;  /* Interrupted user context for signal return */
    
    struct task* next;         /* Linked list for ready queue */
    cap_table_t* cap_table;    /* Capability table */
} task_t;

/* Task management API */
task_t* task_create(const char* name);
void task_set_entry(task_t* task, void (*entry)(void));
int task_set_usermode(task_t* task);
void task_set_args(task_t* task, int argc, uint64_t argv_ptr);
task_t* task_get(uint32_t pid);
void task_set_state(task_t* task, task_state_t state);
task_t* task_current(void);
void task_set_current(task_t* task);
task_t* task_next_ready(void);
void task_delete(uint32_t pid);
/* Detach children when a process exits; parentless zombies are reaped by the
 * scheduler because no live process remains that can wait for them. */
void task_orphan_children(task_t* task);

/* Blocking and sleeping */
void task_sleep_ms(uint32_t ms);
void task_block_current(void* wait_obj);
void task_unblock(task_t* task);

/* Scheduler hooks */
task_t* task_pick_next(task_t* current);
void task_wake_expired(uint64_t now);
void task_request_yield(void);
uint64_t scheduler_tick(irq_frame_t* frame);
void scheduler_start(task_t* first_task);
task_t* task_next_ready_after(task_t* start);

/* Global task list head (for shell and debug) */
extern task_t* task_head;

/* Debugging */
void task_print_info(task_t* task);
void task_list_all(void);

#endif
