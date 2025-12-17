/*
 * test_signals.c - Test signal handling
 * Tests: signal registration, signal delivery, signal masking
 */

#include "../kernel/libc.h"

/* Signal numbers (from kernel syscall.h) */
#define SIGTERM 15
#define SIGKILL 9
#define SIGUSR1 10
#define SIGUSR2 12

/* Syscall numbers */
#define SYS_SIGNAL 37
#define SYS_KILL   41
#define SYS_GETPID 20

int getpid(void) {
    return syscall(SYS_GETPID);
}

int kill(int pid, int sig) {
    return syscall(SYS_KILL, pid, sig);
}

int signal(int sig, void* handler) {
    return syscall(SYS_SIGNAL, sig, handler);
}

volatile int signal_received = 0;
volatile int signal_number = 0;

void signal_handler_usr1(int sig) {
    signal_received = 1;
    signal_number = sig;
    write(1, "Got SIGUSR1!\n", 12);
}

void signal_handler_term(int sig) {
    write(1, "Got SIGTERM - exiting cleanly\n", 30);
    exit(0);
}

int main(int argc, char* argv[]) {
    write(1, "=== Signal Handling Test ===\n", 29);
    
    int pid = getpid();
    printf("PID: %d\n", pid);
    
    /* Test 1: Register signal handler for SIGUSR1 */
    write(1, "\n[Test 1] Registering SIGUSR1 handler...\n", 41);
    int rc = signal(SIGUSR1, (void*)signal_handler_usr1);
    printf("signal() returned: %d\n", rc);
    
    /* Test 2: Register signal handler for SIGTERM */
    write(1, "[Test 2] Registering SIGTERM handler...\n", 40);
    rc = signal(SIGTERM, (void*)signal_handler_term);
    printf("signal() returned: %d\n", rc);
    
    /* Test 3: Send signal to self */
    write(1, "[Test 3] Sending SIGUSR1 to self...\n", 36);
    rc = kill(pid, SIGUSR1);
    printf("kill() returned: %d\n", rc);
    
    if (signal_received) {
        printf("Signal handler was called! (sig=%d)\n", signal_number);
    } else {
        write(1, "Warning: signal handler not called\n", 35);
    }
    
    /* Test 4: Demonstrate signal delivery */
    write(1, "\n[Test 4] Signal delivery demo:\n", 32);
    write(1, "Sleeping briefly, you can kill this process with 'kill' command\n", 66);
    write(1, "Process will handle SIGTERM gracefully\n", 38);
    
    /* Simple busy loop for testing */
    for (int i = 0; i < 1000000; i++) {
        asm volatile("nop");
    }
    
    write(1, "\n=== Signal Test Complete ===\n", 30);
    return 0;
}
