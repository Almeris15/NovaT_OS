#include "syscall.h"
#include "task.h"
#include "console.h"
#include "serial.h"
#include "panic.h"

/* MSR for syscall */
#define MSR_EFER  0xC0000080
#define MSR_STAR  0xC0000081
#define MSR_LSTAR 0xC0000082
#define MSR_SFMASK 0xC0000084

/* EFER bits */
#define EFER_SCE  (1 << 0)  /* System Call Extensions */

/* Assembly syscall entry point */
extern void syscall_entry(void);

static inline uint64_t rdmsr(uint32_t msr) {
    uint32_t low, high;
    __asm__ __volatile__("rdmsr" : "=a"(low), "=d"(high) : "c"(msr));
    return ((uint64_t)high << 32) | low;
}

static inline void wrmsr(uint32_t msr, uint64_t value) {
    uint32_t low = value & 0xFFFFFFFF;
    uint32_t high = (value >> 32) & 0xFFFFFFFF;
    __asm__ __volatile__("wrmsr" : : "c"(msr), "a"(low), "d"(high));
}

void syscall_init(void) {
    /* Enable syscall/sysret in EFER */
    uint64_t efer = rdmsr(MSR_EFER);
    efer |= EFER_SCE;
    wrmsr(MSR_EFER, efer);
    
    /* Set up syscall MSRs */
    /* STAR: bits 32-47 = kernel CS, bits 48-63 = user CS */
    uint64_t star = ((uint64_t)0x08 << 32) | ((uint64_t)0x18 << 48);
    wrmsr(MSR_STAR, star);
    
    /* LSTAR: syscall entry point */
    wrmsr(MSR_LSTAR, (uint64_t)syscall_entry);
    
    /* SFMASK: flags to clear on syscall (IF = interrupt flag) */
    wrmsr(MSR_SFMASK, 0x200);
    
    serial_puts("[syscall] Initialized syscall interface\n");
}

uint64_t syscall_handler(uint64_t syscall_num, uint64_t arg1, uint64_t arg2, uint64_t arg3, uint64_t arg4, uint64_t arg5) {
    (void)arg4;
    (void)arg5;
    
    switch (syscall_num) {
        case SYS_EXIT:
            sys_exit((int)arg1);
            return 0;
        
        case SYS_WRITE:
            return sys_write((int)arg1, (const char*)arg2, (int)arg3);
        
        case SYS_READ:
            return sys_read((int)arg1, (char*)arg2, (int)arg3);
        
        case SYS_GETPID:
            return sys_getpid();
        
        case SYS_YIELD:
            sys_yield();
            return 0;
        
        default:
            serial_printf("[syscall] Unknown syscall: %d\n", (int)syscall_num);
            return -1;
    }
}

void sys_exit(int code) {
    task_t* current = task_current();
    if (current) {
        serial_printf("[syscall] Task %d exiting with code %d\n", current->pid, code);
        task_set_state(current, TASK_EXITING);
        /* Trigger scheduler to switch to another task */
        sys_yield();
    }
}

int sys_write(int fd, const char* buf, int count) {
    if (fd == 1 || fd == 2) { /* stdout/stderr */
        for (int i = 0; i < count; i++) {
            console_putchar(buf[i]);
        }
        return count;
    }
    return -1;
}

int sys_read(int fd, char* buf, int count) {
    (void)fd;
    (void)buf;
    (void)count;
    /* TODO: implement keyboard input buffering */
    return -1;
}

uint32_t sys_getpid(void) {
    task_t* current = task_current();
    return current ? current->pid : 0;
}

void sys_yield(void) {
    /* Force a context switch by triggering scheduler */
    __asm__ __volatile__("int $0x20"); /* Timer interrupt */
}
