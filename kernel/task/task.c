/* Task management: task creation, scheduler, and task lifecycle. */

#include <stdint.h>
#include <stddef.h>
#include <lib/string.h>
#include <stdlib.h>
#include <drivers/serial.h>
#include <task/task.h>
#include <exec/dynlink.h>
#include <arch/x86_64/syscall.h>
#include <arch/x86_64/pic.h>
#include <arch/x86_64/tss.h>
#include <mm/vmm.h>
#include <mm/paging.h>
#include <drivers/timer.h>
#include <task/signal.h>
#include <fs/vfs.h>

/* Task list */
task_t* task_head = NULL;
static task_t* task_tail = NULL;
static task_t* current_task = NULL;
static uint32_t next_pid = 1;
static volatile int scheduler_waiting_for_wakeup;
/* Set by sys_yield() before triggering the scheduler interrupt. A voluntary
 * yield must let lower-priority ready tasks run; the priority guard below is
 * only for timer preemption of a running task. */
static volatile int scheduler_yield_requested;

void task_request_yield(void) {
    scheduler_yield_requested = 1;
}

/* Task creation */
task_t* task_create(const char* name) {
    task_t* task = (task_t*)malloc(sizeof(task_t));
    if (!task) return NULL;
    memset(task, 0, sizeof(task_t));
    task->pid = next_pid++;
    if (next_pid == 0) next_pid = 1;
    strncpy(task->name, name, sizeof(task->name) - 1);
    task->name[sizeof(task->name) - 1] = '\0';
    task->state = TASK_READY;
    task->priority = 10;
    task->tty_fd = -1;
    task->service_log_fd = -1;
    /* Kernel services such as the shell can call filesystem mutation paths
     * directly; give them enough headroom for nested tree/journal operations. */
    task->stack = (uint8_t*)malloc(32768 + sizeof(irq_frame_t));
    if (!task->stack) {
        free(task);
        return NULL;
    }
    task->stack_size = 32768;
    /* The heap only guarantees 8-byte alignment. Align the initial stack top
     * to 16 bytes, then leave the 8-byte gap a normal `call` would leave so
     * the entry function sees the SysV x86-64 stack alignment (rsp % 16 == 8).
     * Without this, aligned SSE spills in variadic helpers such as
     * serial_printf() fault on the first kernel task. */
    uint64_t stack_top = ((uint64_t)task->stack + task->stack_size) & ~0xFULL;
    task->context.rsp = stack_top - sizeof(uint64_t);
    task->context.rbp = task->context.rsp;
    task->context.rflags = 0x202;

    /* Add to task list */
    if (!task_head) {
        task_head = task;
        task_tail = task;
    } else {
        task_tail->next = task;
        task_tail = task;
    }
    task->next = NULL;

    return task;
}

/* Set task entry point */
void task_set_entry(task_t* task, void (*entry)(void)) {
    if (task) task->context.rip = (uint64_t)entry;
}

/* Set task to user mode */
int task_set_usermode(task_t* task) {
    if (!task) return -1;
    page_table_t* page_table = vmm_create_page_table();
    if (!page_table) {
        serial_puts("[task] Failed to create user address space\n");
        return -1;
    }
    task->ring = 3;
    task->page_table = page_table;
    task->user_stack_top = 0x7FFFFFF000ULL;
    task->user_stack_base = task->user_stack_top;
    vma_table_init(&task->vmas);
    return 0;
}

/* Get task by PID */
task_t* task_get(uint32_t pid) {
    for (task_t* t = task_head; t; t = t->next) {
        if (t->pid == pid) return t;
    }
    return NULL;
}

/* Get current task */
task_t* task_current(void) {
    return current_task;
}

/* Set task state */
void task_set_state(task_t* task, task_state_t state) {
    if (task) task->state = state;
}

/* Block current task */
void task_block_current(void* wait_obj) {
    if (!current_task) return;
    current_task->state = TASK_BLOCKED;
    current_task->wait_obj = wait_obj;
}

/* Unblock a task */
void task_unblock(task_t* task) {
    if (!task) return;
    task->wake_tick = 0;
    task->wait_obj = NULL;
    task->state = TASK_READY;
}

/* Children cannot keep pointing at a deleted parent: the scheduler reaps
 * parentless exited tasks, and a child would otherwise unblock a freed task
 * when it exits. Called after the parent left the task list. */
void task_orphan_children(task_t* task) {
    for (task_t* t = task_head; t; t = t->next) {
        if (t->parent == task) {
            t->parent = NULL;
            t->sibling_next = NULL;
        }
    }
    task->first_child = NULL;
}

/* Delete a task */
void task_delete(uint32_t pid) {
    task_t* task = task_get(pid);
    if (!task) return;
    if (task == current_task) {
        serial_puts("[task] Refusing to delete the running task\n");
        return;
    }

    task_t* prev = task_head;
    if (task == task_head) {
        task_head = task->next;
    } else {
        while (prev && prev->next != task) prev = prev->next;
        if (prev) prev->next = task->next;
    }
    if (task_tail == task) task_tail = prev;
    if (task->service_log_fd >= 0) {
        vfs_close(task->service_log_fd);
        task->service_log_fd = -1;
    }
    task_orphan_children(task);
    dynlink_forget_task(task);
    if (task->page_table) {
        /* Drop file-backed shared-mapping references before the page table
         * (and any frames it still maps) is released. */
        sys_mmap_forget_task(task);
        vmm_destroy_page_table((page_table_t*)task->page_table);
        task->page_table = NULL;
    }
    free(task->stack);
    free(task);
}

/* Print task info */
void task_print_info(task_t* task) {
    if (!task) return;
    serial_printf("[task] pid=%d name=%s state=%d priority=%d ring=%d page_table=%p\n",
        task->pid, task->name, task->state, task->priority, task->ring, task->page_table);
}

/* List all tasks */
void task_list_all(void) {
    serial_puts("[kernel] Task list:\n");
    for (task_t* t = task_head; t; t = t->next)
        serial_printf("  pid=%d name=%s state=%d priority=%d ring=%d page_table=%p\n",
            t->pid, t->name, t->state, t->priority, t->ring, t->page_table);
}

/* Next ready task after a given node (round-robin, priority ignored). */
task_t* task_next_ready_after(task_t* start) {
    if (!task_head) return NULL;
    task_t* curr = start ? start->next : task_head;
    if (!curr) curr = task_head;
    task_t* first = curr;
    do {
        if (curr->state == TASK_READY && curr != start) return curr;
        curr = curr->next ? curr->next : task_head;
    } while (curr && curr != first);
    return NULL;
}

/* Pick the next task to run: highest priority among READY tasks, breaking ties
 * round-robin by scanning after the caller. The caller is skipped so that a
 * task never "reschedules" itself; it keeps running when nothing else is
 * ready at its priority. */
task_t* task_pick_next(task_t* current) {
    uint32_t count = 0;
    for (task_t* t = task_head; t; t = t->next) count++;
    if (count == 0) return NULL;

    task_t* start = (current && current->next) ? current->next : task_head;
    task_t* best = NULL;
    task_t* t = start;
    for (uint32_t seen = 0; seen < count; seen++) {
        if (t != current && t->state == TASK_READY &&
            (!best || t->priority > best->priority)) {
            best = t;
        }
        t = t->next ? t->next : task_head;
    }
    return best;
}

/* Next ready task - highest-priority READY task from the head of the list. */
task_t* task_next_ready(void) {
    return task_pick_next(NULL);
}

/* Wake every task whose sleep deadline has been reached. */
void task_wake_expired(uint64_t now) {
    for (task_t* t = task_head; t; t = t->next) {
        if (t->state == TASK_BLOCKED && t->wake_tick != 0 &&
            t->wake_tick <= now) {
            t->wake_tick = 0;
            t->wait_obj = NULL;
            t->state = TASK_READY;
        }
    }
}

/* Wake a task blocked in sleep (or any wake queue) by PID. */
void scheduler_wake(uint32_t pid) {
    task_t* t = task_get(pid);
    if (!t || t->state != TASK_BLOCKED) return;
    t->wake_tick = 0;
    t->wait_obj = NULL;
    t->state = TASK_READY;
}


/* Jump into the first task (non-returning). */
void scheduler_start(task_t* first_task) {
    /* Disable interrupts immediately to prevent timer IRQ from firing
     * during context switch setup, which would corrupt scheduler state. */
    __asm__ __volatile__("cli" ::: "memory");
    serial_puts("[kernel] Starting scheduler (bootstrap)\r\n");
    serial_puts("[kernel] Starting scheduler tasks...\r\n");

    current_task = first_task;
    current_task->state = TASK_RUNNING;

    if (current_task->ring == 3 && current_task->page_table) {
        /* Switch to the task's page table */
        vmm_switch_page_table(current_task->page_table);
        /* Set TSS.RSP0 so timer IRQ in user mode has a valid kernel stack
         * to switch to (privilege change from ring 3 to ring 0). */
        tss_set_rsp0((uint64_t)current_task->stack + current_task->stack_size);

        uint64_t user_rsp = current_task->context.rsp ? current_task->context.rsp : ((uint64_t)current_task->stack + current_task->stack_size);
        /* If rsp points to kernel stack without user access, use a safe user stack location */
        if (user_rsp >= 0xFFFF800000000000ULL) {
            /* Try to allocate a user stack if not set up */
            if (current_task->user_stack_top) {
                user_rsp = current_task->user_stack_top;
            } else {
                /* Fallback to a high user address */
                user_rsp = 0x7FFFFFF000ULL;
            }
        }
        uint64_t user_rflags = current_task->context.rflags ? current_task->context.rflags : 0x202;
        uint64_t user_rip = current_task->context.rip;
        uint64_t user_cs = (uint64_t)USER_CS_SELECTOR;
        uint64_t user_ss = (uint64_t)USER_SS_SELECTOR;

        /* Build iretq frame on kernel stack (low to high: RIP, CS, RFLAGS, RSP, SS). */
        uint64_t kstack = (uint64_t)current_task->stack + current_task->stack_size;
        kstack -= 5 * 8;
        uint64_t* iframe = (uint64_t*)kstack;
        iframe[0] = user_rip;   /* RIP */
        iframe[1] = user_cs;    /* CS */
        iframe[2] = user_rflags; /* RFLAGS */
        iframe[3] = user_rsp;   /* RSP - use user stack */
        iframe[4] = user_ss;    /* SS */

        /* Load user data segments before iretq */
        __asm__ __volatile__(
            "mov $0x23, %%ax\n\t"
            "mov %%ax, %%ds\n\t"
            "mov %%ax, %%es\n\t"
            "mov %%ax, %%fs\n\t"
            "mov %%ax, %%gs\n\t"
            :
            :
            : "ax", "memory");

        /* Build iretq frame on kernel stack and enter user mode */
        /* Disable interrupts so timer IRQ cannot fire during context switch */
        __asm__ __volatile__("cli" ::: "memory");
        __asm__ __volatile__("mov %0, %%rsp\n\t"
                             "iretq\n"
            :
            : "r"(iframe)
            : "memory");
        for (;;) __asm__ __volatile__("hlt");
    } else {
        /* Kernel-mode task */
        serial_printf("[sched] starting kernel task '%s'\n", current_task->name);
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
}

/* Parentless tasks that exit (for example the embedded test program) cannot
 * be waited on. Defer freeing them until the scheduler is running on another
 * stack; freeing a stack that is still executing would corrupt the switch. */
static task_t* pending_reap = NULL;

static void task_reap_pending(void) {
    if (pending_reap && pending_reap != current_task) {
        if (pending_reap->state == TASK_EXITING) {
            task_t* dead = pending_reap;
            pending_reap = NULL;
            serial_puts("[task] reaped orphan\n");
            task_delete(dead->pid);
        } else {
            pending_reap = NULL;
        }
    }
    /* A task that exits with no parent to wait for it keeps a zombie entry and
     * its whole address space forever. Reap every parentless exited task; the
     * caller runs on a different task's stack, so no stack in use is freed. */
    task_t* t = task_head;
    while (t) {
        task_t* next = t->next;
        if (t != current_task && t->parent == NULL &&
            t->state == TASK_EXITING) {
            serial_puts("[task] reaped orphan\n");
            task_delete(t->pid);
        }
        t = next;
    }
}

/* Scheduler tick - called from timer IRQ handler to switch tasks */
uint64_t scheduler_tick(irq_frame_t* frame) {
    if (!current_task) return 0;

    int yield_requested = scheduler_yield_requested;
    scheduler_yield_requested = 0;
    task_reap_pending();
    task_wake_expired(timer_get_ticks());

    /* A user program launched by the kernel shell exits by restarting the
     * shell task. Do not save the exiting syscall frame over that fresh
     * kernel context, and do not return through SYS_EXIT's user frame. */
    if (current_task->pending_kernel_entry &&
        (frame->cs & 3) == 0 && current_task->ring == 0) {
        current_task->pending_kernel_entry = 0;
        current_task->state = TASK_RUNNING;
        if (current_task->page_table) {
            vmm_switch_page_table(current_task->page_table);
        } else {
            vmm_switch_page_table(vmm_kernel_page_table());
        }
        irq_frame_t* entry_frame =
            (irq_frame_t*)((uint64_t)current_task->stack +
                           current_task->stack_size);
        memset(entry_frame, 0, sizeof(*entry_frame));
        entry_frame->rip = current_task->context.rip;
        entry_frame->cs = 0x08;
        entry_frame->rflags = current_task->context.rflags | 0x200;
        entry_frame->rsp = current_task->context.rsp;
        entry_frame->ss = 0x10;
        return (uint64_t)entry_frame;
    }

    /* Save current task's registers from the IRQ frame.
     * irq_frame_t layout matches stack: [0]=r15 ... [112]=rax [136]=rip ... */
    current_task->context.r15 = frame->r15;
    current_task->context.r14 = frame->r14;
    current_task->context.r13 = frame->r13;
    current_task->context.r12 = frame->r12;
    current_task->context.r11 = frame->r11;
    current_task->context.r10 = frame->r10;
    current_task->context.r9  = frame->r9;
    current_task->context.r8  = frame->r8;
    current_task->context.rbp = frame->rbp;
    current_task->context.rdi = frame->rdi;
    current_task->context.rsi = frame->rsi;
    current_task->context.rdx = frame->rdx;
    current_task->context.rcx = frame->rcx;
    current_task->context.rbx = frame->rbx;
    current_task->context.rax = frame->rax;
    current_task->context.rip = frame->rip;
    current_task->context.rflags = frame->rflags;
    /* Long-mode interrupt frames include the interrupted RSP even when the
     * interrupt remains at the same privilege level. */
    if ((frame->cs & 3) == 3) {
        current_task->context.rsp = frame->rsp;
    } else if (current_task->ring == 3 && current_task->state != TASK_EXITING) {
        /* A ring-3 task yielded or blocked inside a syscall (the only way a
         * kernel-CS tick reaches one, since IF is clear in syscall context).
         * Resume it at the user instruction after `syscall`, not at the
         * kernel address inside sys_yield(). */
        current_task->context = current_task->syscall_context;
        current_task->context.rax = current_task->syscall_retval;
    } else {
        current_task->context.rsp = frame->rsp;
    }
    current_task->time_used++;

    /* A ring-3 task that is currently running kernel code just staged a new
     * user image through exec. Enter the staged user context directly instead
     * of looking for another runnable task; otherwise a lone shell task would
     * loop in the kernel forever. */
    if ((frame->cs & 3) == 0 && current_task->ring == 3 &&
        current_task->pending_user_entry && current_task->state == TASK_RUNNING) {
        current_task->pending_user_entry = 0;
        current_task->context = current_task->syscall_context;
        current_task->context.rax = current_task->syscall_retval;
        irq_frame_t* user_frame =
            (irq_frame_t*)((uint64_t)current_task->stack +
                           current_task->stack_size - sizeof(irq_frame_t));
        user_frame->r15 = current_task->context.r15;
        user_frame->r14 = current_task->context.r14;
        user_frame->r13 = current_task->context.r13;
        user_frame->r12 = current_task->context.r12;
        user_frame->r11 = current_task->context.r11;
        user_frame->r10 = current_task->context.r10;
        user_frame->r9  = current_task->context.r9;
        user_frame->r8  = current_task->context.r8;
        user_frame->rbp = current_task->context.rbp;
        user_frame->rdi = current_task->context.rdi;
        user_frame->rsi = current_task->context.rsi;
        user_frame->rdx = current_task->context.rdx;
        user_frame->rcx = current_task->context.rcx;
        user_frame->rbx = current_task->context.rbx;
        user_frame->rax = current_task->context.rax;
        user_frame->rip = current_task->context.rip;
        user_frame->rflags = current_task->context.rflags | 0x200;
        user_frame->cs = (uint64_t)USER_CS_SELECTOR;
        user_frame->int_no = 0;
        user_frame->err_code = 0;
        user_frame->rsp = current_task->context.rsp;
        user_frame->ss = (uint64_t)USER_SS_SELECTOR;
        if (current_task->stack) {
            tss_set_rsp0((uint64_t)current_task->stack + current_task->stack_size);
        }
        return (uint64_t)user_frame;
    }

    task_t* next = task_pick_next(current_task);

    if (!next) {
        if (current_task->state == TASK_BLOCKED) {
            task_t* waiting_task = current_task;
            if (scheduler_waiting_for_wakeup) return 0;
            scheduler_waiting_for_wakeup = 1;
            while (waiting_task->state == TASK_BLOCKED) {
                __asm__ __volatile__("sti\n\thlt\n\tcli" ::: "memory");
            }
            scheduler_waiting_for_wakeup = 0;
            if (waiting_task->state == TASK_READY) {
                waiting_task->state = TASK_RUNNING;
            }
            return 0;
        }
        if (current_task->state == TASK_EXITING) {
            for (;;) __asm__ __volatile__("sti\n\thlt");
        }
        current_task->state = TASK_RUNNING;
        return 0;
    }

    if (!yield_requested && current_task->state == TASK_RUNNING &&
        next->priority < current_task->priority) {
        return 0;
    }

    task_t* prev = current_task;
    scheduler_waiting_for_wakeup = 0;
    if (prev->state == TASK_RUNNING) prev->state = TASK_READY;
    prev->time_used = 0;
    next->state = TASK_RUNNING;
    current_task = next;
    task_t* next_task = next;

    /* Switch page table if the next task has its own page table; kernel tasks
     * must leave a user address space so its teardown cannot free the CR3
     * that is still active. */
    if (next_task->page_table) {
        vmm_switch_page_table(next_task->page_table);
    } else {
        vmm_switch_page_table(vmm_kernel_page_table());
    }
    /* Defer the parentless exited task now that another stack is current. */
    if (prev->state == TASK_EXITING && prev->parent == NULL) {
        pending_reap = prev;
    }
    /* If switching to user mode, ensure TSS.RSP0 is set for privilege transitions */
    if (next_task->ring == 3 && next_task->stack) {
        tss_set_rsp0((uint64_t)next_task->stack + next_task->stack_size);
    }

    /* Build irq_frame_t for next task. Layout matches pop order:
     * pop r15 reads [rsp+0]=r15 ... pop rax reads [rsp+112]=rax,
     * add rsp,16 skips int_no/err_code, iretq reads [rsp+136]=rip ... */
    irq_frame_t* next_frame;
    if (next_task->ring == 3) {
        next_frame = (irq_frame_t*)((uint64_t)next_task->stack +
                                    next_task->stack_size - sizeof(irq_frame_t));
    } else {
        /* Kernel tasks need a full IRET frame, but their saved stack may be
         * live. Use the reserved frame area above the usable task stack. */
        next_frame = (irq_frame_t*)((uint64_t)next_task->stack +
                                    next_task->stack_size);
    }
    next_frame->r15 = next_task->context.r15;
    next_frame->r14 = next_task->context.r14;
    next_frame->r13 = next_task->context.r13;
    next_frame->r12 = next_task->context.r12;
    next_frame->r11 = next_task->context.r11;
    next_frame->r10 = next_task->context.r10;
    next_frame->r9  = next_task->context.r9;
    next_frame->r8  = next_task->context.r8;
    next_frame->rbp = next_task->context.rbp;
    next_frame->rdi = next_task->context.rdi;
    next_frame->rsi = next_task->context.rsi;
    next_frame->rdx = next_task->context.rdx;
    next_frame->rcx = next_task->context.rcx;
    next_frame->rbx = next_task->context.rbx;
    next_frame->rax = next_task->context.rax;
    next_frame->rip = next_task->context.rip;
    next_frame->rflags = next_task->context.rflags;
    next_frame->cs = (next_task->ring == 3) ? (uint64_t)USER_CS_SELECTOR : 0x08ULL;
    next_frame->int_no = 0;
    next_frame->err_code = 0;
    next_frame->rsp = next_task->context.rsp;
    next_frame->ss = (next_task->ring == 3)
        ? (uint64_t)USER_SS_SELECTOR
        : 0x10ULL;

    current_task = next_task;

#if defined(SCHED_TRACE) && SCHED_TRACE
    serial_printf("[sched] -> %s pid=%d ring=%d stack=%lx-%lx ctxrsp=%lx frame=%lx rip=%lx cs=%lx rflags=%lx\n",
                  next_task->name, (int)next_task->pid, (int)next_task->ring,
                  (uint64_t)next_task->stack,
                  (uint64_t)next_task->stack + next_task->stack_size,
                  next_task->context.rsp, (uint64_t)next_frame,
                  next_frame->rip, next_frame->cs, next_frame->rflags);
#endif
    return (uint64_t)next_frame;
}

/* Sleep for ms milliseconds using a tick deadline. */
void task_sleep_ms(uint32_t ms) {
    if (!current_task) return;

    /* Convert to 100 Hz ticks, rounding up so a short sleep still yields. */
    uint64_t wait_ticks = ((uint64_t)ms * 100 + 999) / 1000;
    if (wait_ticks == 0) wait_ticks = 1;
    uint64_t deadline = timer_get_ticks() + wait_ticks;

    /* Block until the tick handler reaches the deadline. The scheduler
     * resumes a ring-3 task at its captured user context. */
    current_task->wake_tick = deadline;
    task_block_current(NULL);
    sys_yield();
    current_task->wake_tick = 0;
}

/* Set argc/argv for task */
void task_set_args(task_t* task, int argc, uint64_t argv_ptr) {
    if (task) {
        task->context.rdi = (uint64_t)argc;
        task->context.rsi = argv_ptr;
    }
}
