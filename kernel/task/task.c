#include <stdint.h>
#include <string.h>
#include <task/task.h>
#include <debug.h>
#include <mm/heap.h>
#include <drivers/console.h>
#include <mm/vmm.h>
#include <drivers/serial.h>
#include <drivers/timer.h>
#include <arch/x86_64/tss.h>
#include <task/signal.h>

/* Global task state */
static task_t* task_head = NULL;
static uint32_t next_pid = 1;
static task_t* current_task = NULL;
static uint64_t scheduler_ticks = 0;

#define AGING_INTERVAL_TICKS 50  /* ~0.5s at 100 Hz */

/* Task state names for debugging */
static const char* task_state_names[] = {
    "READY",
    "RUNNING",
    "BLOCKED",
    "EXITING"
};

static void task_free(task_t* task) {
    if (!task) return;
    if (task->page_table) {
        vmm_destroy_page_table((page_table_t*)task->page_table);
    }
    if (task->cap_table) {
        free(task->cap_table);
    }
    if (task->stack) {
        free(task->stack);
    }
    free(task);
}

static void cleanup_exiting_tasks(task_t* exclude) {
    task_t* prev = NULL;
    task_t* curr = task_head;
    while (curr) {
        if (curr != exclude && curr->state == TASK_EXITING) {
            task_t* dead = curr;
            curr = curr->next;
            if (prev) {
                prev->next = curr;
            } else {
                task_head = curr;
            }
            task_free(dead);
            continue;
        }
        prev = curr;
        curr = curr->next;
    }
}

/* Create a new task */
task_t* task_create(const char* name) {
    task_t* task = (task_t*)malloc(sizeof(task_t));
    if (!task) return NULL;
    
    /* Initialize task fields */
    task->pid = next_pid++;
    task->state = TASK_READY;
    task->priority = 10;  /* Default priority */
    task->time_slice = 50; /* 50ms time slice */
    task->time_used = 0;
    task->wake_tick = 0;
    task->wait_obj = NULL;
    task->wait_next = NULL;
    task->parent = NULL;
    task->first_child = NULL;
    task->sibling_next = NULL;
    task->exit_code = 0;
    task->user_stack_top = 0;
    task->user_stack_base = 0;
    
    /* Process group and session (job control) */
    task->pgid = 0;
    task->sid = 0;
    task->tty_fd = -1;
    task->process_group_next = NULL;
    task->session_next = NULL;

    /* musl port fields */
    task->brk_base = 0;
    task->brk_current = 0;
    task->fs_base = 0;
    task->tid_address = NULL;
    task->uid = 0;
    task->gid = 0;
    
    /* Capability table */
    task->cap_table = (cap_table_t*)malloc(sizeof(cap_table_t));
    if (task->cap_table) {
        cap_table_init(task->cap_table);
    }
    
    /* Set name */
    if (name) {
        strncpy(task->name, name, sizeof(task->name) - 1);
        task->name[sizeof(task->name) - 1] = '\0';
    } else {
        snprintf(task->name, sizeof(task->name), "Task_%d", task->pid);
    }
    
    /* Allocate kernel stack (8KB) */
    task->stack = (uint8_t*)malloc(8192);
    if (!task->stack) {
        free(task);
        return NULL;
    }
    task->stack_size = 8192;
    
    /* Initialize context - RSP points to top of stack */
    task->context.rsp = (uint64_t)task->stack + task->stack_size;
    task->context.rbp = task->context.rsp;
    task->context.rflags = 0x202;  /* IF=1, reserved bit set */
    task->context.rip = 0;         /* Entry point (set by task_set_entry) */
    
    /* Default to kernel mode (ring 0) */
    task->ring = 0;
    task->page_table = NULL;  /* NULL means use kernel page table */
    
    /* Other registers zeroed */
    task->context.rax = 0;
    task->context.rbx = 0;
    task->context.rcx = 0;
    task->context.rdx = 0;
    task->context.rsi = 0;
    task->context.rdi = 0;
    task->context.r8 = 0;
    task->context.r9 = 0;
    task->context.r10 = 0;
    task->context.r11 = 0;
    task->context.r12 = 0;
    task->context.r13 = 0;
    task->context.r14 = 0;
    task->context.r15 = 0;
    
    /* Add to task list */
    if (!task_head) {
        task_head = task;
        task->next = NULL;
    } else {
        task_t* curr = task_head;
        while (curr->next) {
            curr = curr->next;
        }
        curr->next = task;
        task->next = NULL;
    }
    
    return task;
}

/* Set task entry point */
void task_set_entry(task_t* task, void (*entry)(void)) {
    if (task) {
        task->context.rip = (uint64_t)entry;
    }
}

void task_set_args(task_t* task, int argc, uint64_t argv_ptr) {
    if (task) {
        /* Set x86-64 System V ABI calling convention:
           rdi = argc (first argument)
           rsi = argv_ptr (second argument) */
        task->context.rdi = (uint64_t)argc;
        task->context.rsi = argv_ptr;
    }
}

void task_set_usermode(task_t* task) {
    if (!task) return;
    
    /* Create page table for user mode */
    task->page_table = vmm_create_page_table();
    if (!task->page_table) {
        serial_puts("[task] Failed to create page table for user mode\n");
        return;
    }
    
    /* Set up user stack (demand-paged) */
    uint64_t user_stack_top;
    if (vmm_setup_user_stack((page_table_t*)task->page_table, &user_stack_top) != 0) {
        serial_puts("[task] Failed to setup user stack\n");
        vmm_destroy_page_table((page_table_t*)task->page_table);
        task->page_table = NULL;
        return;
    }
    
    /* Update task to user mode */
    task->ring = 3;
    task->user_stack_top = user_stack_top;
    task->user_stack_base = user_stack_top - USER_STACK_SIZE; /* lowest address */
    task->context.rsp = user_stack_top - 16;  /* Leave some red zone */
    task->context.rbp = user_stack_top - 16;
    
    /* Avoid heavy formatted logging here (early user-mode setup). Emit a
     * compact COM1 breadcrumb containing a single-letter marker and the PID
     * low nibble so we can observe progress without risking varargs/stack
     * corruption from nested prints. */
    char pid_char = '0' + (task->pid % 10);
    __asm__ __volatile__("mov $0x3F8, %%dx; mov $'T', %%al; out %%al, %%dx" ::: "dx", "al");
    serial_putc(pid_char);
}

/* Get task by PID */
task_t* task_get(uint32_t pid) {
    task_t* curr = task_head;
    while (curr) {
        if (curr->pid == pid) {
            return curr;
        }
        curr = curr->next;
    }
    return NULL;
}

/* Change task state */
void task_set_state(task_t* task, task_state_t state) {
    if (task) {
        task->state = state;
    }
}

/* Get current running task */
task_t* task_current(void) {
    return current_task;
}

/* Set current running task */
void task_set_current(task_t* task) {
    current_task = task;
}

/* Simple round-robin scheduler - get next ready task */
task_t* task_next_ready(void) {
    task_t* best = NULL;
    task_t* curr = task_head;
    while (curr) {
        if (curr->state == TASK_READY) {
            if (!best || curr->priority > best->priority) {
                best = curr;
            }
        }
        curr = curr->next;
    }
    return best;
}

/* Pick highest-priority ready task; if equal priority, prefer the one after current for fairness */
static task_t* task_pick_next(task_t* from) {
    task_t* best = NULL;
    task_t* curr = from ? from->next : task_head;
    if (!curr) curr = task_head;
    task_t* first = curr;

    /* Single pass to honor list order for fairness within same priority */
    do {
        if (curr->state == TASK_READY) {
            if (!best || curr->priority > best->priority) {
                best = curr;
            }
        }
        curr = curr->next ? curr->next : task_head;
    } while (curr && curr != first);
    return best;
}

static void wake_sleeping_tasks(uint64_t now_tick) {
    task_t* curr = task_head;
    while (curr) {
        if (curr->state == TASK_BLOCKED && curr->wake_tick && curr->wake_tick <= now_tick) {
            curr->wake_tick = 0;
            curr->wait_obj = NULL;
            curr->state = TASK_READY;
        }
        curr = curr->next;
    }
}

static void age_ready_tasks(void) {
    task_t* curr = task_head;
    while (curr) {
        if (curr->state == TASK_READY && curr->priority < 255) {
            curr->priority++;
        }
        curr = curr->next;
    }
}

/* Save current context, pick next, and build a frame for a task switch. */
uint64_t scheduler_tick(irq_frame_t* frame) {
    if (!current_task) {
        /* No scheduler running yet */
        return 0;
    }

    scheduler_ticks++;
    cleanup_exiting_tasks(current_task);
    wake_sleeping_tasks(timer_get_ticks());
    if ((scheduler_ticks % AGING_INTERVAL_TICKS) == 0) {
        age_ready_tasks();
    }

    /* Save current task context from interrupt frame */
    current_task->context.rax = frame->rax;
    current_task->context.rbx = frame->rbx;
    current_task->context.rcx = frame->rcx;
    current_task->context.rdx = frame->rdx;
    current_task->context.rsi = frame->rsi;
    current_task->context.rdi = frame->rdi;
    current_task->context.rbp = frame->rbp;
    current_task->context.r8  = frame->r8;
    current_task->context.r9  = frame->r9;
    current_task->context.r10 = frame->r10;
    current_task->context.r11 = frame->r11;
    current_task->context.r12 = frame->r12;
    current_task->context.r13 = frame->r13;
    current_task->context.r14 = frame->r14;
    current_task->context.r15 = frame->r15;
    current_task->context.rip = frame->rip;
    current_task->context.rflags = frame->rflags;
    current_task->context.rsp = (uint64_t)frame + sizeof(irq_frame_t);
    current_task->time_used++;

    /* If exiting, do not keep running. */
    if (current_task->state == TASK_EXITING) {
        current_task->state = TASK_BLOCKED; /* Keep it off the run queue */
    }

    /* Compute if time slice expired (ticks are ~10ms). */
    uint32_t slice_ticks = current_task->time_slice / 10;
    if (slice_ticks == 0) slice_ticks = 1;
    int slice_over = current_task->time_used >= slice_ticks;

    task_t* best_ready = task_pick_next(current_task);
    int preempt = 0;
    if (!best_ready) {
        preempt = 0; /* Nothing else to run */
    } else if (current_task->state != TASK_RUNNING && current_task->state != TASK_READY) {
        preempt = 1;
    } else if (best_ready->priority > current_task->priority) {
        preempt = 1; /* Higher priority ready task */
    } else if (slice_over && best_ready->priority == current_task->priority) {
        preempt = 1; /* Same priority but slice expired */
    }

    if (!preempt) {
        current_task->state = TASK_RUNNING;
        /* Deliver pending signals before returning to user mode */
        signal_deliver();
        return 0;
    }

    /* Prepare current for requeue if still runnable */
    if (current_task->state == TASK_RUNNING) {
        current_task->state = TASK_READY;
    }
    current_task->time_used = 0;
    best_ready->state = TASK_RUNNING;
    current_task = best_ready;
    task_t* next = best_ready;
    /* Scheduler breadcrumb for debugging */
    if (debug_get_level() <= LOG_DEBUG) {
        serial_printf("[sched] switch: -> pid=%u name=%s\n", next->pid, next->name);
    }
    
    /* Switch page table if user mode */
    if (next->ring == 3 && next->page_table) {
        /* Update TSS.RSP0 to the next task's kernel stack so interrupts
         * that arrive while running in user mode will use the correct
         * kernel stack. */
        tss_set_rsp0((uint64_t)next->stack + next->stack_size);
        vmm_switch_page_table((page_table_t*)next->page_table);
    }

    /* Build an interrupt frame on the next task's stack */
    irq_frame_t* nf = (irq_frame_t*)(next->context.rsp - sizeof(irq_frame_t));
    nf->rax = next->context.rax;
    nf->rbx = next->context.rbx;
    nf->rcx = next->context.rcx;
    nf->rdx = next->context.rdx;
    nf->rsi = next->context.rsi;
    nf->rdi = next->context.rdi;
    nf->rbp = next->context.rbp;
    nf->r8  = next->context.r8;
    nf->r9  = next->context.r9;
    nf->r10 = next->context.r10;
    nf->r11 = next->context.r11;
    nf->r12 = next->context.r12;
    nf->r13 = next->context.r13;
    nf->r14 = next->context.r14;
    nf->r15 = next->context.r15;
    nf->int_no = frame->int_no;
    nf->err_code = frame->err_code;
    nf->rip = next->context.rip;
    /* Set appropriate CS/SS for privilege transition. For user-mode tasks
     * we must return with user CS/SS selectors so that iretq performs a
     * privilege-level change. For kernel tasks, preserve the current CS. */
    if (next->ring == 3) {
        nf->cs = USER_CS_SELECTOR;
    } else {
        nf->cs = frame->cs;
    }
    nf->rflags = next->context.rflags ? next->context.rflags : 0x202;
    /* Provide RSP/SS for iretq when returning to user mode. */
    nf->rsp = next->context.rsp;
    nf->ss = (next->ring == 3) ? USER_SS_SELECTOR : 0;

    /* Return the new stack pointer to irq_common so it restores next task */
    return (uint64_t)nf;
}

/* Jump into the first task (non-returning). */
void scheduler_start(task_t* first_task) {
    /* Breadcrumb: indicate scheduler_start was reached */
    __asm__ __volatile__("mov $0x3F8, %%dx; mov $'S', %%al; out %%al, %%dx" ::: "dx", "al");
    if (!first_task) {
        return;
    }
    scheduler_ticks = 0;
    current_task = first_task;
    current_task->state = TASK_RUNNING;
    /* Ensure IF is set */
    if ((current_task->context.rflags & 0x200) == 0) {
        current_task->context.rflags |= 0x200;
    }
    /* If the first task is a user-mode task, we need to switch page tables
     * and perform a privilege-level change using `iretq`. Build the stack
     * layout expected by `iretq` (RIP, CS, RFLAGS, RSP, SS) by pushing
     * the fields in reverse order, then execute `iretq`. For kernel-mode
     * tasks, continue using a direct jump into the entry point. */
    if (current_task->ring == 3 && current_task->page_table) {
        /* Set TSS.RSP0 to this task's kernel stack so interrupts will use it. */
        tss_set_rsp0((uint64_t)current_task->stack + current_task->stack_size);
        /* Switch to the task's page table so the user stack and code are mapped */
        vmm_switch_page_table((page_table_t*)current_task->page_table);

        /* Build the iret frame and return to user mode. */
        uint64_t user_rsp = current_task->context.rsp;
        uint64_t user_rflags = current_task->context.rflags ? current_task->context.rflags : 0x202;
        uint64_t user_rip = current_task->context.rip;
        uint64_t user_cs = (uint64_t)USER_CS_SELECTOR;
        uint64_t user_ss = (uint64_t)USER_SS_SELECTOR;

        /* Breadcrumb: mark just before performing the iretq to user mode */
        __asm__ __volatile__("mov $0x3F8, %%dx; mov $'R', %%al; out %%al, %%dx" ::: "dx", "al");
        __asm__ __volatile__(
            "cli\n"
            "pushq %0\n"   /* push SS */
            "pushq %1\n"   /* push RSP */
            "pushq %2\n"   /* push RFLAGS */
            "pushq %3\n"   /* push CS */
            "pushq %4\n"   /* push RIP */
            "iretq\n"
            :
            : "r"(user_ss), "r"(user_rsp), "r"(user_rflags), "r"(user_cs), "r"(user_rip)
            : "memory");
        /* iretq does not return */
        for (;;) __asm__ __volatile__("hlt");
    }

        /* Kernel-mode task: mark and then set stack and jump to task entry. This does not return. */
        __asm__ __volatile__("mov $0x3F8, %%dx; mov $'K', %%al; out %%al, %%dx" ::: "dx", "al");
        __asm__ __volatile__(
                "mov %0, %%rsp\n"
                "mov %1, %%rbp\n"
                "pushq %2\n"
                "popfq\n"
                "jmp *%3\n"
                :
                : "r"(current_task->context.rsp),
                    "r"(current_task->context.rbp),
                    "r"(current_task->context.rflags),
                    "r"(current_task->context.rip)
                : "memory");
}

/* Next ready task after a given node (round-robin) */
task_t* task_next_ready_after(task_t* start) {
    if (!task_head) return NULL;
    task_t* curr = start ? start->next : task_head;
    if (!curr) curr = task_head;
    task_t* first = curr;
    do {
        if (curr->state == TASK_READY) {
            return curr;
        }
        curr = curr->next ? curr->next : task_head;
    } while (curr != first);
    return NULL;
}

void task_block_current(void* wait_obj) {
    if (!current_task) return;
    current_task->state = TASK_BLOCKED;
    current_task->wait_obj = wait_obj;
    current_task->wait_next = NULL;
    current_task->time_used = 0;
    __asm__ __volatile__("int $0x20");
}

void task_unblock(task_t* task) {
    if (!task) return;
    if (task->state == TASK_BLOCKED) {
        task->state = TASK_READY;
        task->wake_tick = 0;
        task->wait_obj = NULL;
        task->wait_next = NULL;
        task->time_used = 0;
    }
}

void task_sleep_ms(uint32_t ms) {
    task_t* t = current_task;
    if (!t) {
        /* Early boot fallback: busy wait */
        uint64_t target = timer_get_ticks() + (ms * 100 / 1000);
        while (timer_get_ticks() < target) {
            __asm__ __volatile__("hlt");
        }
        return;
    }

    uint64_t now = timer_get_ticks();
    uint64_t delta = (ms * 100) / 1000; /* ticks @100Hz */
    if (delta == 0) delta = 1;
    t->wake_tick = now + delta;
    t->state = TASK_BLOCKED;
    t->time_used = 0;
    __asm__ __volatile__("int $0x20");
}

void task_reap(void) {
    cleanup_exiting_tasks(current_task);
}

/* Delete task and free resources */
void task_delete(uint32_t pid) {
    task_t* prev = NULL;
    task_t* curr = task_head;
    
    while (curr) {
        if (curr->pid == pid) {
            /* Remove from list */
            if (prev) {
                prev->next = curr->next;
            } else {
                task_head = curr->next;
            }
            task_free(curr);
            return;
        }
        prev = curr;
        curr = curr->next;
    }
}

/* Print task info for debugging */
void task_print_info(task_t* task) {
    if (!task) return;
    
    console_printf(
        "[PID:%d] %s | State:%s | Priority:%d | Stack:0x%016llX\n",
        task->pid,
        task->name,
        (task->state < 4) ? task_state_names[task->state] : "UNKNOWN",
        task->priority,
        (uint64_t)task->stack
    );
}

/* List all tasks */
void task_list_all(void) {
    console_printf("=== Task List ===\n");
    task_t* curr = task_head;
    uint32_t count = 0;
    
    while (curr) {
        task_print_info(curr);
        count++;
        curr = curr->next;
    }
    
    console_printf("Total: %d tasks\n", count);
}
