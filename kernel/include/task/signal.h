#ifndef _SIGNAL_H
#define _SIGNAL_H

#include <stdint.h>
#include <arch/x86_64/syscall.h>

/* Signal numbers */
#define SIGHUP    1   /* Hangup detected on controlling terminal or death of controlling process */
#define SIGINT    2   /* Interrupt from keyboard (Ctrl+C) */
#define SIGQUIT   3   /* Quit from keyboard */
#define SIGILL    4   /* Illegal Instruction */
#define SIGTRAP   5   /* Trace/breakpoint trap */
#define SIGABRT   6   /* Abort signal from abort() */
#define SIGBUS    7   /* Bus error (bad memory access) */
#define SIGFPE    8   /* Floating point exception */
#define SIGKILL   9   /* Kill signal (cannot be caught or ignored) */
#define SIGUSR1   10  /* User-defined signal 1 */
#define SIGSEGV   11  /* Invalid memory reference */
#define SIGUSR2   12  /* User-defined signal 2 */
#define SIGPIPE   13  /* Broken pipe: write to pipe with no readers */
#define SIGALRM   14  /* Alarm clock */
#define SIGTERM   15  /* Termination signal */
#define SIGCHLD   17  /* Child process terminated or stopped */
#define SIGCONT   18  /* Continue if stopped */
#define SIGSTOP   19  /* Stop process (cannot be caught or ignored) */
#define SIGTSTP   20  /* Stop typed at terminal */
#define SIGTTIN   21  /* Background process attempting read */
#define SIGTTOU   22  /* Background process attempting write */

#define NSIG      32  /* Number of signals */

/* Signal actions */
#define SIG_DFL   0   /* Default action */
#define SIG_IGN   1   /* Ignore signal */
#define SIG_KILL  2   /* Kill process immediately (internal, not user-visible) */

/* Typedef for signal handler function pointer */
typedef void (*sighandler_t)(int);

/* sigaction structure for signal handler registration */
typedef struct {
    sighandler_t sa_handler;  /* Handler or SIG_DFL/SIG_IGN */
    uint32_t sa_flags;        /* Flags (unused for now) */
    uint32_t sa_mask;         /* Signal mask during handler (unused for now) */
} sigaction_t;

/* Pending signal information */
typedef struct {
    uint32_t pending;         /* Bitmask of pending signals (NSIG bits) */
    sigaction_t handlers[NSIG]; /* Signal handlers */
} signal_ctx_t;

/* Initialize signal subsystem */
void signal_init(void);

/* Register a signal handler */
int signal_register(int signum, sighandler_t handler, void* trampoline);

/* Send a signal to a task */
int signal_send(uint32_t target_pid, int signum);

/* Check and deliver pending signals to current task */
void signal_deliver(syscall_saved_context_t* context, uint64_t* user_rsp, uint64_t syscall_result);
uint64_t signal_restore_context(syscall_saved_context_t* context, uint64_t* user_rsp);

/* Deliver SIGSEGV to current task (for stack overflow, invalid access) */
void signal_deliver_sigsegv(void);

/* Helper: get signal name for debugging */
const char* signal_name(int signum);

#endif
