/* Task management: task creation, scheduler, and task lifecycle. */

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdlib.h>
#include <drivers/serial.h>
#include <task/task.h>
#include <arch/x86_64/syscall.h>
#include <arch/x86_64/pic.h>
#include <arch/x86_64/tss.h>
#include <mm/vmm.h>
#include <mm/paging.h>
#include <task/signal.h>

/* Task list */
task_t* task_head = NULL;
static task_t* task_tail = NULL;
static task_t* current_task = NULL;
static uint32_t next_pid = 1;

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
    task->stack = (uint8_t*)malloc(8192);
    if (!task->stack) {
        free(task);
        return NULL;
    }
    task->stack_size = 8192;
    task->context.rsp = (uint64_t)task->stack + task->stack_size - sizeof(uint64_t);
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
    if (task) task->state = TASK_READY;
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
    if (task->page_table) {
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

/* Next ready task after a given node (round-robin) */
task_t* task_next_ready_after(task_t* start) {
    if (!task_head) return NULL;
    task_t* curr = start ? start->next : task_head;
    if (!curr) curr = task_head;
    task_t* first = curr;
    do {
        if (curr->state == TASK_READY) return curr;
        curr = curr->next ? curr->next : task_head;
    } while (curr && curr != first);
    return NULL;
}

/* Next ready task - scans all tasks and returns the highest-priority READY one */
task_t* task_next_ready(void) {
    if (!task_head) return NULL;
    task_t* best = NULL;
    for (task_t* t = task_head; t; t = t->next) {
        if (t->state == TASK_READY && (!best || t->priority > best->priority))
            best = t;
    }
    return best;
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

/* Scheduler tick - called from timer IRQ handler to switch tasks */
uint64_t scheduler_tick(irq_frame_t* frame) {
    if (!current_task) return 0;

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
    /* The CPU pushes RSP and SS only on a privilege change. For a kernel
     * interrupt the interrupted stack pointer is the address just above
     * RFLAGS; reading frame->rsp would pick up unrelated caller data. */
    if ((frame->cs & 3) == 3) {
        current_task->context.rsp = frame->rsp;
    } else {
        current_task->context.rsp = (uint64_t)frame + offsetof(irq_frame_t, rsp);
    }
    current_task->time_used++;

    task_t* next = task_next_ready();

    if (!next) {
        current_task->state = TASK_RUNNING;
        return 0;
    }

    if (current_task->state == TASK_RUNNING &&
        next->priority < current_task->priority) {
        current_task->state = TASK_RUNNING;
        return 0;
    }

    if (current_task->state == TASK_RUNNING) current_task->state = TASK_READY;
    current_task->time_used = 0;
    next->state = TASK_RUNNING;
    current_task = next;
    task_t* next_task = next;

    /* Switch page table if the next task has its own page table */
    if (next_task->page_table) {
        vmm_switch_page_table(next_task->page_table);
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
        /* A same-privilege iretq pops only RIP/CS/RFLAGS, so build the frame
         * such that RSP after iretq lands exactly on the saved context RSP. */
        next_frame = (irq_frame_t*)(next_task->context.rsp -
                                    offsetof(irq_frame_t, rsp));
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

    return (uint64_t)next_frame;
}

/* Sleep for ms milliseconds */
void task_sleep_ms(uint32_t ms) {
    (void)ms;
    if (!current_task) return;
    task_block_current((void*)NULL);
    sys_yield();
}

/* Set argc/argv for task */
void task_set_args(task_t* task, int argc, uint64_t argv_ptr) {
    if (task) {
        task->context.rdi = (uint64_t)argc;
        task->context.rsi = argv_ptr;
    }
}
