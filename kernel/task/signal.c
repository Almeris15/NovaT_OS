#include <task/signal.h>
#include <task/task.h>
#include <drivers/serial.h>
#include <string.h>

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

int signal_register(int signum, sighandler_t handler) {
    if (signum < 1 || signum >= NSIG) return -1;
    if (signum == SIGKILL || signum == SIGSTOP) {
        /* These cannot be caught */
        return -1;
    }
    
    task_t* cur = task_current();
    if (!cur) return -1;
    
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
    target->pending_signals |= (1 << signum);
    
    /* If target was blocked on something, wake it to process signal */
    if (target->state == TASK_BLOCKED) {
        target->state = TASK_READY;
        target->wait_obj = NULL;
    }
    
    serial_printf("[signal] %s sent to pid %u\n", signal_name(signum), target_pid);
    return 0;
}

void signal_deliver(void) {
    task_t* cur = task_current();
    if (!cur || !cur->pending_signals) return;
    
    /* Check each signal in order */
    for (int sig = 1; sig < NSIG; sig++) {
        if (!(cur->pending_signals & (1 << sig))) continue;
        
        /* Clear this signal from pending */
        cur->pending_signals &= ~(1 << sig);
        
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
            /* User-defined handler - call it */
            serial_printf("[signal] Calling handler for signal %d in task %u\n", sig, cur->pid);
            handler(sig);
        }
    }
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
    
    /* Mark SIGSEGV as pending */
    cur->pending_signals |= (1 << SIGSEGV);
    
    /* If target was blocked on something, wake it to process signal */
    if (cur->state == TASK_BLOCKED) {
        cur->state = TASK_READY;
        cur->wait_obj = NULL;
    }
    
    serial_printf("[signal] SIGSEGV queued for pid %u\n", cur->pid);
}
