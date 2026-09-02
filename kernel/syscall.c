#include "syscall.h"
#include "task.h"
#include "console.h"
#include "serial.h"
#include "panic.h"
#include "fs/vfs.h"
#include "elf.h"
#include "vmm.h"
#include "heap.h"
#include "string.h"
#include "signal.h"
#include "pipe.h"
#include "cow.h"

static int is_user_ptr(const void* ptr, uint64_t len) {
    uint64_t start = (uint64_t)ptr;
    if (len == 0) return 1;
    /* Must be below kernel base and not overflow */
    if (start >= KERNEL_BASE) return 0;
    uint64_t end = start + len - 1;
    if (end < start || end >= KERNEL_BASE) return 0;
    /* Check that start and end pages are present */
    page_table_t* cur = vmm_get_current_page_table();
    int ok = 0;
    if (cur) {
        uint64_t p1 = vmm_get_physical(cur, start);
        uint64_t p2 = vmm_get_physical(cur, end);
        ok = (p1 != 0) && (p2 != 0);
        free(cur);
    }
    return ok;
}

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

        case SYS_OPEN:
            if (!is_user_ptr((const void*)arg1, 1)) return -1;
            return sys_open((const char*)arg1);

        case SYS_CLOSE:
            return sys_close((int)arg1);

        case SYS_STAT:
            if (!is_user_ptr((const void*)arg1, 1)) return -1;
            return sys_stat((const char*)arg1, (void*)arg2);

        case SYS_UNLINK:
            if (!is_user_ptr((const void*)arg1, 1)) return -1;
            return sys_unlink((const char*)arg1);

        case SYS_EXEC:
            if (!is_user_ptr((const void*)arg1, 1)) return -1;
            return sys_exec((const char*)arg1);

        case SYS_FORK:
            return sys_fork();
        case SYS_WAIT:
            if (!is_user_ptr((const void*)arg1, sizeof(int))) return -1;
            return sys_wait((int*)arg1);
        
        case SYS_KILL:
            return sys_kill((uint32_t)arg1, (int)arg2);
        
        case SYS_SIGNAL:
            return sys_signal((int)arg1, (void*)arg2);
        
        case SYS_PIPE:
            if (!is_user_ptr((const void*)arg1, sizeof(int)*2)) return -1;
            return sys_pipe((int*)arg1);
        
        default:
            serial_printf("[syscall] Unknown syscall: %d\n", (int)syscall_num);
            return -1;
    }
}

void sys_exit(int code) {
    task_t* current = task_current();
    if (current) {
        serial_printf("[syscall] Task %d exiting with code %d\n", current->pid, code);
        current->exit_code = code;
        task_set_state(current, TASK_EXITING);
        /* Wake parent if waiting */
        if (current->parent) {
            task_unblock(current->parent);
        }
        /* Trigger scheduler to switch to another task */
        sys_yield();
    }
}

int sys_write(int fd, const char* buf, int count) {
    if (count < 0) return -1;
    if (!is_user_ptr(buf, (uint64_t)count)) return -1;
    if (fd == 1 || fd == 2) { /* stdout/stderr */
        for (int i = 0; i < count; i++) {
            console_putchar(buf[i]);
        }
        return count;
    }
    /* Forward other fds to VFS */
    return vfs_write(fd, buf, (uint32_t)count);
}

int sys_read(int fd, char* buf, int count) {
    if (count < 0) return -1;
    if (!is_user_ptr(buf, (uint64_t)count)) return -1;
    /* For now, read via VFS */
    return vfs_read(fd, buf, (uint32_t)count);
}

uint32_t sys_getpid(void) {
    task_t* current = task_current();
    return current ? current->pid : 0;
}

void sys_yield(void) {
    /* Force a context switch by triggering scheduler */
    __asm__ __volatile__("int $0x20"); /* Timer interrupt */
}

int sys_open(const char* path) {
    return vfs_open(path);
}

int sys_close(int fd) {
    return vfs_close(fd);
}

int sys_stat(const char* path, void* user_stat) {
    vfs_stat_t st;
    if (vfs_stat(path, &st) != 0) return -1;
    /* Copy to user-provided buffer (validate and use bounded copy) */
    if (!is_user_ptr(user_stat, sizeof(vfs_stat_t))) return -1;
    if (safe_memcpy(user_stat, sizeof(vfs_stat_t), &st, sizeof(vfs_stat_t)) != 0) return -1;
    return 0;
}

int sys_unlink(const char* path) {
    return vfs_unlink(path);
}

int sys_exec(const char* path) {
    task_t* t = task_current();
    if (!t) return -1;
    /* Prepare user mode */
    task_set_usermode(t);
    if (t->ring != 3 || !t->page_table) return -1;
    uint64_t entry = 0;
    if (elf_load(path, t, &entry) != 0) return -1;
    /* Switch to user page table; next schedule jump will use entry */
    vmm_switch_page_table((page_table_t*)t->page_table);
    return 0;
}

int sys_exec_with_args(const char* path, int argc, const char** argv) {
    task_t* t = task_current();
    if (!t) return -1;
    /* Prepare user mode */
    task_set_usermode(t);
    if (t->ring != 3 || !t->page_table) return -1;
    uint64_t entry = 0;
    if (elf_load_with_args(path, t, &entry, argc, argv) != 0) return -1;
    /* Switch to user page table; next schedule jump will use entry */
    vmm_switch_page_table((page_table_t*)t->page_table);
    return 0;
}

int sys_fork(void) {
    task_t* parent = task_current();
    if (!parent) return -1;
    task_t* child = task_create("child");
    if (!child) return -1;
    /* Clone address space if user mode */
    if (parent->ring == 3 && parent->page_table) {
        /* For CoW fork: initially share parent's pages, mark as CoW */
        child->page_table = vmm_clone_page_table((page_table_t*)parent->page_table);
        
        /* Mark pages in cloned table as CoW to enable on-demand copying */
        extern void cow_mark_shared_pages(page_table_t* pt);
        cow_mark_shared_pages((page_table_t*)child->page_table);
        
        child->ring = 3;
    } else {
        child->page_table = NULL; child->ring = 0;
    }
    /* Copy context so child resumes after syscall; set rax=0 in child */
    child->context = parent->context;
    child->context.rax = 0;
    child->state = TASK_READY;
    /* Link parent/child */
    child->parent = parent;
    child->sibling_next = parent->first_child;
    parent->first_child = child;
    /* Return child's PID to parent */
    return (int)child->pid;
}

int sys_wait(int* status_out) {
    task_t* parent = task_current();
    if (!parent) return -1;
    /* Scan children for an exited one */
    task_t* prev = NULL;
    task_t* curr = parent->first_child;
    while (curr) {
        if (curr->state == TASK_EXITING) {
            int pid = (int)curr->pid;
            int status = curr->exit_code;
            /* Unlink child from list */
            if (prev) prev->sibling_next = curr->sibling_next;
            else parent->first_child = curr->sibling_next;
            /* Free task */
            task_delete(curr->pid);
            /* Copy status to user */
            if (status_out && is_user_ptr(status_out, sizeof(int))) {
                *status_out = status;
            }
            return pid;
        }
        prev = curr;
        curr = curr->sibling_next;
    }
    /* No exited child found: block parent until a child exits */
    task_block_current((void*)parent);
    return 0;
}
int sys_kill(uint32_t pid, int signum) {
    if (signum < 1 || signum >= 32) return -1;
    return signal_send(pid, signum);
}

int sys_signal(int signum, void* handler) {
    if (signum < 1 || signum >= 32) return -1;
    /* handler can be NULL (use default), SIG_IGN (1), or function pointer */
    return signal_register(signum, (void (*)(int))handler);
}

int sys_pipe(int* fds) {
    if (!fds) return -1;
    int write_fd;
    int read_fd = pipe_create(&write_fd);
    if (read_fd < 0) return -1;
    fds[0] = read_fd;
    fds[1] = write_fd;
    return 0;
}