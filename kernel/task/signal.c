#include <task/signal.h>
#include <task/task.h>
#include <drivers/serial.h>
#include <lib/string.h>
#include <mm/vmm.h>

/* Global signal names for debugging */
static const char* signal_names[] = {
    "",         /* 0 (unused) */
    "HUP",      /* 1 */
    "INT",      /* 2 */
    "QUIT",     /* 3 */
    "ILL",      /* 4 */
    "TRAP",     /* 5 */
    "ABRT",     /* 6 */
    "BUS",      /* 7 */
    "FPE",      /* 8 */
    "KILL",     /* 9 */
    "USR1",     /* 10 */
    "SEGV",     /* 11 */
    "USR2",     /* 12 */
    "PIPE",     /* 13 */
    "ALRM",     /* 14 */
    "TERM",     /* 15 */
    "STKFLT",   /* 16 */
    "CHLD",     /* 17 */
    "CONT",     /* 18 */
    "STOP",     /* 19 */
    "TSTP",     /* 20 */
    "TTIN",     /* 21 */
    "TTOU",     /* 22 */
};

void signal_init(void) {
    serial_puts("[signal] Initializing signal subsystem\n");
}

int signal_register(int signum, sighandler_t handler, void* trampoline) {
    if (signum < 1 || signum >= NSIG) return -1;
    if (signum == SIGKILL || signum == SIGSTOP) {
        /* These cannot be caught */
        return -1;
    }

    task_t* cur = task_current();
    if (!cur) return -1;

    if ((uintptr_t)handler > (uintptr_t)SIG_IGN) {
        page_table_t* pt = vmm_get_current_page_table();
        if (!pt || !vmm_is_user_accessible(pt, (uint64_t)(uintptr_t)handler) ||
            !trampoline || !vmm_is_user_accessible(pt, (uint64_t)(uintptr_t)trampoline)) {
            return -1;
        }
        cur->signal_trampoline = trampoline;
    }

    cur->signal_handlers[signum] = (void*)handler;
    return 0;
}

int signal_send(uint32_t target_pid, int signum) {
    if (signum < 1 || signum >= NSIG) return -1;
    
    task_t* target = task_get(target_pid);
    if (!target) return -1;
    
    /* SIGKILL and SIGSTOP bypass handlers and directly kill/stop */
    if (signum == SIGKILL) {
        target->state = TASK_EXITING;
        target->exit_code = 128 + signum;
        serial_printf("[signal] SIGKILL sent to pid %u\n", target_pid);
        return 0;
    }
    
    if (signum == SIGSTOP) {
        target->state = TASK_BLOCKED;
        serial_printf("[signal] SIGSTOP sent to pid %u\n", target_pid);
        return 0;
    }
    
    /* For other signals, mark as pending */
    target->pending_signals |= (1u << signum);
    
    /* If target was blocked on something, wake it to process signal */
    if (target->state == TASK_BLOCKED) {
        target->state = TASK_READY;
        target->wait_obj = NULL;
    }
    
    serial_printf("[signal] %s sent to pid %u\n", signal_name(signum), target_pid);
    return 0;
}

static void save_signal_context(context_t* destination,
                                const syscall_saved_context_t* source,
                                uint64_t user_rsp) {
    destination->r15 = source->r15;
    destination->r14 = source->r14;
    destination->r13 = source->r13;
    destination->r12 = source->r12;
    destination->r11 = source->r11;
    destination->r10 = source->r10;
    destination->r9 = source->r9;
    destination->r8 = source->r8;
    destination->rbp = source->rbp;
    destination->rdi = source->rdi;
    destination->rsi = source->rsi;
    destination->rdx = source->rdx;
    destination->rcx = source->rcx;
    destination->rbx = source->rbx;
    destination->rax = source->rax;
    destination->rip = source->rcx;
    destination->rflags = source->r11;
    destination->rsp = user_rsp;
}

void signal_deliver(syscall_saved_context_t* context, uint64_t* user_rsp,
                    uint64_t syscall_result) {
    task_t* cur = task_current();
    if (!cur || !context || !user_rsp || !cur->pending_signals || cur->signal_active) return;

    context->rax = syscall_result;
    
    /* Check each signal in order */
    for (int sig = 1; sig < NSIG; sig++) {
        uint32_t signal_mask = 1u << sig;
        if (!(cur->pending_signals & signal_mask)) continue;
        
        /* Clear this signal from pending */
        cur->pending_signals &= ~signal_mask;
        
        /* Get handler */
        sighandler_t handler = (sighandler_t)cur->signal_handlers[sig];
        
        /* Job control signals have special default actions */
        if (sig == SIGTSTP || sig == SIGTTIN || sig == SIGTTOU || sig == SIGSTOP) {
            /* Default action: stop the process */
            cur->state = TASK_BLOCKED;
            serial_printf("[signal] Task %u stopped by signal %d (%s)\n", cur->pid, sig, signal_name(sig));
            return;
        }
        
        if (sig == SIGCONT) {
            /* Default action: continue if stopped */
            if (cur->state == TASK_BLOCKED) {
                cur->state = TASK_READY;
                serial_printf("[signal] Task %u continued by signal %d (%s)\n", cur->pid, sig, signal_name(sig));
            }
            continue;
        }
        
        if (handler == NULL || handler == (sighandler_t)SIG_DFL) {
            /* Default action */
            if (sig == SIGTERM || sig == SIGINT || sig == SIGQUIT || sig == SIGSEGV || sig == SIGBUS || sig == SIGILL || sig == SIGFPE) {
                cur->state = TASK_EXITING;
                cur->exit_code = 128 + sig;
                serial_printf("[signal] Task %u terminated by signal %d (%s)\n", cur->pid, sig, signal_name(sig));
                return;
            }
            /* Other defaults: ignore for now */
        } else if (handler == (sighandler_t)SIG_IGN) {
            /* Ignore signal */
            continue;
        } else {
            page_table_t* pt = vmm_get_current_page_table();
            uint64_t old_rsp = *user_rsp;
            if (!pt || old_rsp < 16 || !cur->signal_trampoline) {
                cur->state = TASK_EXITING;
                cur->exit_code = 128 + SIGSEGV;
                return;
            }

            uint64_t handler_rsp = ((old_rsp - 16) & ~0xFULL) + 8;
            if (handler_rsp >= old_rsp ||
                vmm_prepare_user_write(pt, handler_rsp, sizeof(uint64_t)) != 0 ||
                !vmm_is_user_accessible(pt, (uint64_t)(uintptr_t)handler) ||
                !vmm_is_user_accessible(pt, (uint64_t)(uintptr_t)cur->signal_trampoline)) {
                cur->state = TASK_EXITING;
                cur->exit_code = 128 + SIGSEGV;
                return;
            }

            save_signal_context(&cur->signal_context, context, old_rsp);
            *(uint64_t*)(uintptr_t)handler_rsp = (uint64_t)(uintptr_t)cur->signal_trampoline;
            cur->signal_active = 1;
            context->rcx = (uint64_t)(uintptr_t)handler;
            context->rdi = (uint64_t)sig;
            *user_rsp = handler_rsp;
            serial_printf("[signal] Delivering signal %d to task %u in user mode\n", sig, cur->pid);
            return;
        }
    }
}

uint64_t signal_restore_context(syscall_saved_context_t* context, uint64_t* user_rsp) {
    task_t* cur = task_current();
    if (!cur || !context || !user_rsp || !cur->signal_active) return (uint64_t)-1;

    context_t* saved = &cur->signal_context;
    context->r15 = saved->r15;
    context->r14 = saved->r14;
    context->r13 = saved->r13;
    context->r12 = saved->r12;
    context->r11 = saved->rflags;
    context->r10 = saved->r10;
    context->r9 = saved->r9;
    context->r8 = saved->r8;
    context->rbp = saved->rbp;
    context->rdi = saved->rdi;
    context->rsi = saved->rsi;
    context->rdx = saved->rdx;
    context->rcx = saved->rip;
    context->rbx = saved->rbx;
    context->rax = saved->rax;
    *user_rsp = saved->rsp;
    cur->signal_active = 0;
    serial_printf("[signal] Restored task %u after user handler\n", cur->pid);
    return saved->rax;
}

const char* signal_name(int signum) {
    if (signum < 0 || signum >= NSIG) return "???";
    if (signum < (int)(sizeof(signal_names)/sizeof(signal_names[0]))) {
        return signal_names[signum];
    }
    return "???";
}

/* Deliver SIGSEGV to current task (for stack overflow, invalid access) */
void signal_deliver_sigsegv(void) {
    task_t* cur = task_current();
    if (!cur) return;

    cur->pending_signals &= ~(1u << SIGSEGV);
    cur->exit_code = 128 + SIGSEGV;
    cur->state = TASK_EXITING;
    if (cur->parent) task_unblock(cur->parent);
    serial_printf("[signal] SIGSEGV terminating pid %u\n", cur->pid);
}
