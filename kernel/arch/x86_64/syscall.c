#include <arch/x86_64/syscall.h>
#include <task/task.h>
#include <drivers/console.h>
#include <drivers/serial.h>
#include <panic.h>
#include <fs/vfs.h>
#include <fs/btrfs.h>
#include <fs/devfs.h>
#include <exec/elf.h>
#include <exec/dynlink.h>
#include <mm/vmm.h>
#include <mm/heap.h>
#include <lib/string.h>
#include <task/signal.h>
#include <task/pipe.h>
#include <mm/cow.h>
#include <mm/paging.h>
#include <mm/oom_handler.h>
#include <capability/capability.h>
#include <drivers/timer.h>
#include <drivers/time.h>
#include <shell/shell.h>

#ifndef USERMODE_TEST
#define USERMODE_TEST 0
#endif

__attribute__((aligned(4096))) static uint8_t syscall_stack[4096];
extern uint64_t kernel_rsp;
extern uint64_t user_rsp;
#define SYSCALL_PATH_MAX 256

static int is_user_ptr(const void* ptr, uint64_t len) {
    uint64_t start = (uint64_t)ptr;
    if (len == 0) return 1;
    /* Must be below kernel base and not overflow */
    if (start >= KERNEL_BASE) return 0;
    uint64_t end = start + len - 1;
    if (end < start || end >= KERNEL_BASE) return 0;
    /* Check every page so a mapped first and last page cannot hide a gap. */
    page_table_t* cur = vmm_get_current_page_table();
    if (!cur) return 0;

    uint64_t page = start & ~0xFFFULL;
    uint64_t last_page = end & ~0xFFFULL;
    for (;;) {
        if (!vmm_is_user_accessible(cur, page)) return 0;
        if (page == last_page) break;
        page += 0x1000;
    }
    return 1;
}

static int prepare_user_output(void* ptr, uint64_t len) {
    if (!is_user_ptr(ptr, len)) return -1;
    if (len == 0) return 0;
    page_table_t* current = vmm_get_current_page_table();
    return vmm_prepare_user_write(current, (uint64_t)ptr, len);
}

/* Copy a bounded, NUL-terminated user string before passing it to kernel code.
 * Validate each page before the first byte read from that page. */
static int copy_user_string(const char* user, char* kernel, size_t capacity) {
    if (!user || !kernel || capacity == 0) return -1;
    uint64_t start = (uint64_t)user;
    for (size_t i = 0; i < capacity; i++) {
        uint64_t address = start + i;
        if (address < start || address >= 0x0000800000000000ULL) return -1;
        if ((i == 0 || (address & 0xFFFULL) == 0) &&
            !is_user_ptr((const void*)address, 1)) return -1;
        kernel[i] = *(const char*)address;
        if (kernel[i] == '\0') return 0;
    }
    kernel[capacity - 1] = '\0';
    return -1;
}

/* Validate an argv/envp-style user array and every string it references. */
static int validate_user_string_array(const char** array, int count) {
    if (count < 0 || count > 64) return 0;
    if (count == 0) return 1;
    if (!is_user_ptr(array, (uint64_t)count * sizeof(char*))) return 0;
    for (int i = 0; i < count; i++) {
        const char* s = array[i];
        if (!s) continue;
        if (!is_user_ptr(s, 1)) return 0;
        uint64_t len = 0;
        while (len < 4096) {
            if (s[len] == '\0') break;
            if ((len & 0xFFF) == 0 && !is_user_ptr(s + len, 1)) return 0;
            len++;
        }
        if (len == 4096) return 0;
    }
    return 1;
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
    
    /* Set up kernel stack for syscall entry */
    kernel_rsp = (uint64_t)syscall_stack + 4096;

    serial_puts("[syscall] Initialized syscall interface\n");
}

static uint64_t syscall_dispatch(uint64_t syscall_num, uint64_t arg1, uint64_t arg2,
                                 uint64_t arg3, uint64_t arg4, uint64_t arg5, uint64_t arg6,
                                 syscall_saved_context_t* saved_context) {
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
        {
            char path[SYSCALL_PATH_MAX];
            if (copy_user_string((const char*)arg1, path, sizeof(path)) != 0) return -1;
            return sys_open(path);
        }

        case SYS_CLOSE:
            return sys_close((int)arg1);

        case SYS_STAT:
        {
            char path[SYSCALL_PATH_MAX];
            if (copy_user_string((const char*)arg1, path, sizeof(path)) != 0) return -1;
            return sys_stat(path, (void*)arg2);
        }

        case SYS_UNLINK:
        {
            char path[SYSCALL_PATH_MAX];
            if (copy_user_string((const char*)arg1, path, sizeof(path)) != 0) return -1;
            return sys_unlink(path);
        }

        case SYS_READDIR:
        {
            char path[SYSCALL_PATH_MAX];
            uint64_t capacity = arg3;
            if (copy_user_string((const char*)arg1, path, sizeof(path)) != 0 ||
                capacity > 256 ||
                (capacity && (capacity > UINT64_MAX / sizeof(vfs_dirent_t) ||
                 prepare_user_output((void*)arg2,
                                     capacity * sizeof(vfs_dirent_t)) != 0)))
                return -1;
            return vfs_readdir_entries(path, (vfs_dirent_t*)arg2,
                                       (uint32_t)capacity);
        }

        case SYS_EXEC:
        {
            char path[SYSCALL_PATH_MAX];
            if (copy_user_string((const char*)arg1, path, sizeof(path)) != 0) return -1;
            return sys_exec(path);
        }

        case SYS_EXEC_WITH_ARGS:
        {
            char path[SYSCALL_PATH_MAX];
            if (copy_user_string((const char*)arg1, path, sizeof(path)) != 0) return -1;
            if (!validate_user_string_array((const char**)arg3, (int)arg2)) return -1;
            return sys_exec_with_args(path, (int)arg2, (const char**)arg3);
        }

        case SYS_EXEC_WITH_ARGS_ENV:
        {
            char path[SYSCALL_PATH_MAX];
            if (copy_user_string((const char*)arg1, path, sizeof(path)) != 0) return -1;
            if (!validate_user_string_array((const char**)arg3, (int)arg2)) return -1;
            if (!validate_user_string_array((const char**)arg5, (int)arg4)) return -1;
            return sys_exec_with_args_env(path, (int)arg2,
                                          (const char**)arg3, (int)arg4,
                                          (const char**)arg5);
        }

        case SYS_FORK:
            return sys_fork(saved_context, user_rsp);
        case SYS_WAIT:
            /* The status pointer is optional, as in POSIX wait(NULL). */
            if (arg1 && prepare_user_output((void*)arg1, sizeof(int)) != 0)
                return -1;
            return sys_wait((int*)arg1);
        
        case SYS_KILL:
            return sys_kill((uint32_t)arg1, (int)arg2);
        
        case SYS_SIGNAL:
            return sys_signal((int)arg1, (void*)arg2, (void*)arg3);
        
        case SYS_PIPE:
            return sys_pipe((int*)arg1);
        
        case SYS_MMAP:
            return (uint64_t)sys_mmap((void*)arg1, arg2, (int)arg3, (int)arg4, (int)arg5, (int64_t)arg6);
        
        case SYS_MUNMAP:
            return sys_munmap((void*)arg1, arg2);

        case SYS_MSYNC:
            return sys_msync((void*)arg1, arg2, (int)arg3);

#if USERMODE_TEST
        case SYS_TEST_FREE_FRAMES:
            return oom_free_frames();
#endif
        
        case SYS_SETSID:
            return sys_setsid();
        
        case SYS_SETPGID:
            return sys_setpgid((uint32_t)arg1, (uint32_t)arg2);
        
        case SYS_GETPGID:
            return sys_getpgid((uint32_t)arg1);
        
        case SYS_TCGETPGRP:
            return sys_tcgetpgrp((int)arg1);
        
        case SYS_TCSETPGRP:
            return sys_tcsetpgrp((int)arg1, (uint32_t)arg2);

        case SYS_MPROTECT:
            return sys_mprotect((void*)arg1, arg2, (int)arg3);

        case SYS_DLOPEN:
        {
            char path[SYSCALL_PATH_MAX];
            if (copy_user_string((const char*)arg1, path, sizeof(path)) != 0) return 0;
            return (uint64_t)sys_dlopen(path, (int)arg2);
        }

        case SYS_DLSYM:
        {
            char symbol[SYSCALL_PATH_MAX];
            if (copy_user_string((const char*)arg2, symbol, sizeof(symbol)) != 0) return 0;
            return (uint64_t)sys_dlsym((void*)arg1, symbol);
        }

        case SYS_DLCLOSE:
            return sys_dlclose((void*)arg1);

        case SYS_CAP_CREATE:
            return sys_cap_create((uint32_t)arg1, (uint32_t)arg2);

        case SYS_CAP_GRANT:
            return sys_cap_grant((int)arg1, (uint32_t)arg2, (int)arg3, (int)arg4);

        case SYS_CAP_REVOKE:
            return sys_cap_revoke((int)arg1);

        case SYS_IPC_SEND:
            return sys_ipc_send((int)arg1, (void*)arg2);

        case SYS_IPC_RECV:
            return sys_ipc_recv((int)arg1, (void*)arg2);

        case SYS_IPC_CALL:
            return sys_ipc_call((int)arg1, (void*)arg2, (void*)arg3);

        case SYS_IPC_NOTIFY:
            return sys_ipc_notify((int)arg1, (uint32_t)arg2);

        case SYS_RENAME:
        {
            char oldpath[SYSCALL_PATH_MAX], newpath[SYSCALL_PATH_MAX];
            if (copy_user_string((const char*)arg1, oldpath, sizeof(oldpath)) != 0 ||
                copy_user_string((const char*)arg2, newpath, sizeof(newpath)) != 0)
                return -1;
            return vfs_rename(oldpath, newpath);
        }
        case SYS_MKDIR:
        {
            char path[SYSCALL_PATH_MAX];
            if (copy_user_string((const char*)arg1, path, sizeof(path)) != 0)
                return -1;
            return vfs_mkdir(path, (uint32_t)arg2);
        }
        case SYS_FSYNC:
            /* Flush the specific descriptor; Btrfs commits synchronously, so
             * vfs_fsync validates the descriptor and invokes btrfs_sync for
             * Btrfs-backed files (devices/memfs have nothing to flush). */
            return vfs_fsync((int)arg1);

        /* musl port syscalls */
        case SYS_BRK:
            return (uint64_t)sys_brk((void*)arg1);
        case SYS_ARCH_PRCTL:
            return sys_arch_prctl((int)arg1, arg2);
        case SYS_OPENAT:
        {
            char path[SYSCALL_PATH_MAX];
            if (copy_user_string((const char*)arg2, path, sizeof(path)) != 0) return -1;
            return sys_openat((int)arg1, path, (int)arg3, (int)arg4);
        }
        case SYS_LSEEK:
            return (uint64_t)sys_lseek((int)arg1, (int64_t)arg2, (int)arg3);
        case SYS_FSTAT:
            if (!is_user_ptr((void*)arg2, sizeof(vfs_stat_t))) return -1;
            return sys_fstat((int)arg1, (void*)arg2);
        case SYS_EXIT_GROUP:
            sys_exit_group((int)arg1);
            return 0;
        case SYS_SET_TID_ADDRESS:
            if (arg1 && prepare_user_output((void*)arg1, sizeof(int)) != 0)
                return -1;
            return sys_set_tid_address((int*)arg1);
        case SYS_CLOCK_GETTIME:
            if (!is_user_ptr((void*)arg2, 16)) return -1;
            return sys_clock_gettime((int)arg1, (void*)arg2);
        case SYS_NANOSLEEP:
            if (arg2 && prepare_user_output((void*)arg2, 16) != 0) return -1;
            return sys_nanosleep((const void*)arg1, (void*)arg2);
        case SYS_RT_SIGACTION:
            if (arg3 && prepare_user_output((void*)arg3, 8) != 0) return -1;
            return sys_rt_sigaction((int)arg1, (const void*)arg2, (void*)arg3, arg4);
        case SYS_RT_SIGPROCMASK:
            if (arg3 && prepare_user_output((void*)arg3, 8) != 0) return -1;
            return sys_rt_sigprocmask((int)arg1, (const void*)arg2, (void*)arg3, arg4);
        case SYS_IOCTL:
            return sys_ioctl((int)arg1, arg2, (void*)arg3);
        case SYS_ACCESS:
        {
            char path[SYSCALL_PATH_MAX];
            if (copy_user_string((const char*)arg1, path, sizeof(path)) != 0) return -1;
            return sys_access(path, (int)arg2);
        }
        case SYS_DUP:
            return sys_dup((int)arg1);
        case SYS_DUP2:
            return sys_dup2((int)arg1, (int)arg2);
        case SYS_FUTEX:
            return sys_futex((uint32_t*)arg1, (int)arg2, (uint32_t)arg3, (const void*)arg4, (uint32_t*)arg5, (uint32_t)arg6);
        case SYS_UNAME:
            if (!is_user_ptr((void*)arg1, 390)) return -1;
            return sys_uname((void*)arg1);
        case SYS_READV:
            return (uint64_t)sys_readv((int)arg1, (const void*)arg2, (int)arg3);
        case SYS_WRITEV:
            return (uint64_t)sys_writev((int)arg1, (const void*)arg2, (int)arg3);
        case SYS_GETUID:
        case SYS_GETEUID:
            return task_current() ? (int)task_current()->uid : 0;
        case SYS_GETGID:
        case SYS_GETEGID:
            return task_current() ? (int)task_current()->gid : 0;
        case SYS_GETTID:
            return sys_gettid();
        case SYS_MADVISE:
            return sys_madvise((void*)arg1, arg2, (int)arg3);
        case SYS_SIGALTSTACK:
            if (arg2 && prepare_user_output((void*)arg2, 24) != 0) return -1;
            return sys_sigaltstack((const void*)arg1, (void*)arg2);
        case SYS_CLONE:
            /* Phase 1: no thread support; return ENOSYS so musl falls
             * back to fork/single-threaded path. */
            return -38;

        case SYS_SIGRETURN:
            return signal_restore_context(saved_context, &user_rsp);

        default:
            serial_printf("[syscall] Unknown syscall: %d\n", (int)syscall_num);
            return -1;
    }
}

uint64_t syscall_handler(uint64_t syscall_num, uint64_t arg1, uint64_t arg2,
                         uint64_t arg3, uint64_t arg4, uint64_t arg5, uint64_t arg6,
                         syscall_saved_context_t* saved_context) {
    /* Record where to resume the caller if this syscall yields or blocks.
     * The syscall ABI keeps the user return RIP in RCX and the user RSP in
     * the global saved by syscall_entry. */
    task_t* caller = task_current();
    if (caller && saved_context) {
        context_t* uc = &caller->syscall_context;
        uc->r15 = saved_context->r15;
        uc->r14 = saved_context->r14;
        uc->r13 = saved_context->r13;
        uc->r12 = saved_context->r12;
        uc->r11 = saved_context->r11;
        uc->r10 = saved_context->r10;
        uc->r9 = saved_context->r9;
        uc->r8 = saved_context->r8;
        uc->rbp = saved_context->rbp;
        uc->rdi = saved_context->rdi;
        uc->rsi = saved_context->rsi;
        uc->rdx = saved_context->rdx;
        uc->rcx = saved_context->rcx;
        uc->rbx = saved_context->rbx;
        uc->rax = 0;
        uc->rsp = user_rsp;
        uc->rip = saved_context->rcx;
        uc->rflags = saved_context->r11 | 0x200;
        caller->syscall_retval = 0;
    }

    uint64_t result = syscall_dispatch(syscall_num, arg1, arg2, arg3, arg4, arg5, arg6,
                                       saved_context);
    if (saved_context) {
        saved_context->rax = result;
        /* A successful exec replaced this task's image: return straight to
         * the new user entry instead of the instruction after `syscall`. */
        if (result == 0 && caller && caller->pending_user_entry &&
            (syscall_num == SYS_EXEC || syscall_num == SYS_EXEC_WITH_ARGS ||
             syscall_num == SYS_EXEC_WITH_ARGS_ENV)) {
            caller->pending_user_entry = 0;
            saved_context->rcx = caller->context.rip;
            saved_context->r11 = caller->context.rflags | 0x200;
            user_rsp = caller->context.rsp;
            return result;
        }
        if (syscall_num != SYS_EXIT && syscall_num != SYS_YIELD) {
            signal_deliver(saved_context, &user_rsp, result);
        }
    }
    return result;
}

void sys_exit(int code) {
    task_t* current = task_current();
    if (current) {
        serial_printf("[syscall] Task %d exiting with code %d\n", current->pid, code);
        if (current->return_to_shell && current->ring == 3) {
            page_table_t* user_pt = (page_table_t*)current->page_table;
            page_table_t* shell_pt =
                (page_table_t*)current->shell_page_table;
            /* The shell task survives exec, but the command image does not.
             * Its un-waited children must not remain attached to the reused
             * shell task indefinitely. */
            task_orphan_children(current);
            /* Release the exiting image's bookkeeping while its page table is
             * still the task's: dynamic objects and shared file references
             * must not outlive the address space that owns them. */
            dynlink_forget_task(current);
            sys_mmap_forget_pages(user_pt);
            vmm_switch_page_table(shell_pt ? shell_pt : vmm_kernel_page_table());
            current->page_table = shell_pt;
            if (user_pt) vmm_destroy_page_table(user_pt);
            current->ring = 0;
            current->user_stack_top = 0;
            current->user_stack_base = 0;
            current->brk_base = 0;
            current->brk_current = 0;
            current->fs_base = 0;
            current->tid_address = NULL;
            current->signal_active = 0;
            current->pending_signals = 0;
            memset(current->signal_handlers, 0,
                   sizeof(current->signal_handlers));
            current->return_to_shell = 0;
            current->pending_user_entry = 0;
            current->pending_kernel_entry = 1;
            memset(&current->context, 0, sizeof(current->context));
            uint64_t stack_top =
                ((uint64_t)current->stack + current->stack_size) & ~0xFULL;
            current->context.rsp = stack_top - sizeof(uint64_t);
            current->context.rbp = current->context.rsp;
            current->context.rip = (uint64_t)shell_run;
            current->context.rflags = 0x202;
            task_set_state(current, TASK_READY);
            /* The scheduler's pending-kernel-entry path resumes at shell_run
             * without returning through the exiting user syscall frame. */
            sys_yield();
            return;
        }
        current->exit_code = code;
        /* Children cannot be waited for after their parent exits. Detach them
         * now, not only when the parent is eventually reaped, so a zombie
         * parent cannot keep an orphaned child alive indefinitely. */
        task_orphan_children(current);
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
    if (fd == 1 || fd == 2) { /* stdout/stderr -> serial or service log capture */
        task_t* current = task_current();
        if (current && current->service_log_fd >= 0) {
            int written = vfs_write(current->service_log_fd, buf,
                                    (uint32_t)count);
            return written < 0 ? -1 : written;
        }
        for (int i = 0; i < count; i++) {
            serial_putc(buf[i]);
        }
        return count;
    }
    /* Forward other fds to VFS */
    return vfs_write(fd, buf, (uint32_t)count);
}

int sys_read(int fd, char* buf, int count) {
    if (count < 0) return -1;
    if (prepare_user_output(buf, (uint64_t)count) != 0) return -1;
    if (fd == 0) {
        /* Standard input is the active console TTY, not an ordinary VFS
         * descriptor.  Route line input to the same keyboard-backed device
         * used by /dev/tty0. */
        return devfs_read("/dev/tty0", buf, (uint32_t)count);
    }
    /* For now, read via VFS */
    return vfs_read(fd, buf, (uint32_t)count);
}

uint32_t sys_getpid(void) {
    task_t* current = task_current();
    return current ? current->pid : 0;
}

void sys_yield(void) {
    /* Mark this as a voluntary yield so the scheduler may switch to a
     * lower-priority ready task as well as an equal/higher one. */
    extern void task_request_yield(void);
    task_request_yield();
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
    if (prepare_user_output(user_stat, sizeof(vfs_stat_t)) != 0) return -1;
    if (safe_memcpy(user_stat, sizeof(vfs_stat_t), &st, sizeof(vfs_stat_t)) != 0) return -1;
    return 0;
}

int sys_unlink(const char* path) {
    return vfs_unlink(path);
}

/* Disable maskable interrupts and return the previous RFLAGS. exec rebuilds the
 * current task's address space while the task is already marked ring 3; a timer
 * tick in that window would treat the kernel frame as a syscall return and
 * overwrite the staged user entry/RSP with stale state. The load is bounded and
 * memory-backed, so masking ticks for its duration is safe. */
static inline uint64_t exec_enter_critical(void) {
    uint64_t flags;
    __asm__ __volatile__("pushfq; popq %0; cli" : "=r"(flags) :: "memory");
    return flags;
}

static inline void exec_leave_critical(uint64_t flags) {
    __asm__ __volatile__("pushq %0; popfq" :: "r"(flags) : "memory", "cc");
}

static int sys_exec_common(const char* path, int argc, const char** argv,
                           int envc, const char** envp) {
    task_t* t = task_current();
    if (!t) return -1;
    uint64_t flags = exec_enter_critical();
    /* A new image replaces the task's dynamic-linker registry, but the old
     * image must stay runnable if the replacement turns out to be invalid.
     * Remember what the task already owns and retire it only after the new
     * image has been validated and loaded. */
    uint32_t old_objs = dynlink_snapshot_task(t);
    /* Keep the doomed generation out of symbol resolution while the new image
     * loads; otherwise a shared dependency would be reused from the address
     * space about to be destroyed. */
    dynlink_isolate_snapshot(t, old_objs);
    /* A rejected image must leave the caller runnable: task_set_usermode
     * replaces the address space before the ELF is validated, so keep the old
     * state and roll back on failure instead of stranding the task in ring 3
     * with an empty page table. */
    page_table_t* old_pt = (page_table_t*)t->page_table;
    int old_ring = t->ring;
    uint64_t old_stack_top = t->user_stack_top;
    uint64_t old_stack_base = t->user_stack_base;
    context_t old_context = t->context;
    vma_table_t old_vmas = t->vmas;
    /* Prepare user mode */
    if (task_set_usermode(t) != 0) {
        t->vmas = old_vmas;
        dynlink_restore_snapshot(t, old_objs);
        exec_leave_critical(flags);
        return -1;
    }
    page_table_t* new_pt = (page_table_t*)t->page_table;
    if (t->ring != 3 || !new_pt) {
        t->page_table = old_pt;
        t->ring = old_ring;
        t->user_stack_top = old_stack_top;
        t->user_stack_base = old_stack_base;
        t->context = old_context;
        t->vmas = old_vmas;
        dynlink_restore_snapshot(t, old_objs);
        if (new_pt && new_pt != old_pt) vmm_destroy_page_table(new_pt);
        exec_leave_critical(flags);
        return -1;
    }
    uint64_t entry = 0;
    if (elf_load_with_args_env(path, t, &entry, argc, argv, envc, envp) != 0) {
        t->page_table = old_pt;
        t->ring = old_ring;
        t->user_stack_top = old_stack_top;
        t->user_stack_base = old_stack_base;
        t->context = old_context;
        t->vmas = old_vmas;
        /* The failed attempt's objects live in new_pt: release them against
         * that table so their pages are unmapped there, not in the restored
         * old address space. The pre-existing objects stay valid, so a
         * rejected exec no longer destroys a live process's dlopen handles. */
        t->page_table = new_pt;
        dynlink_discard_after(t, old_objs);
        t->page_table = old_pt;
        dynlink_restore_snapshot(t, old_objs);
        vmm_destroy_page_table(new_pt);
        exec_leave_critical(flags);
        return -1;
    }
    /* The replacement is validated and loaded. Retire the old image's objects
     * against the old page table, which still owns their pages. */
    t->page_table = old_pt;
    dynlink_release_snapshot(t, old_objs);
    t->page_table = new_pt;
    /* Stage the new image for the next scheduler entry. A kernel-mode caller
     * (the shell) returns to its loop for one more turn; the timer or the next
     * sys_yield() then resumes at the new user entry point. */
    t->syscall_context = t->context;
    t->syscall_retval = 0;
    t->pending_user_entry = 1;
    if (old_ring == 0 && strcmp(t->name, "shell") == 0) {
        t->shell_page_table = old_pt;
        t->return_to_shell = 1;
        vmm_switch_page_table(new_pt);
    } else {
        vmm_switch_page_table(new_pt);
        if (old_pt && old_ring == 3) {
            /* exec from user mode: the replaced address space is dead. Release
             * its shared-mapping references before freeing the page table, or
             * the frames and registry slots outlive the process. Safe here
             * because the kernel already runs on the new CR3. */
            sys_mmap_forget_pages(old_pt);
            vmm_destroy_page_table(old_pt);
        }
    }
    exec_leave_critical(flags);
    return 0;
}

int sys_exec(const char* path) {
    return sys_exec_common(path, 0, NULL, 0, NULL);
}

int sys_exec_with_args(const char* path, int argc, const char** argv) {
    return sys_exec_common(path, argc, argv, 0, NULL);
}

int sys_exec_with_args_env(const char* path, int argc, const char** argv,
                           int envc, const char** envp) {
    return sys_exec_common(path, argc, argv, envc, envp);
}

int sys_fork(const syscall_saved_context_t* saved_context, uint64_t user_rsp_value) {
    task_t* parent = task_current();
    if (!parent || !saved_context || parent->ring != 3 || !parent->page_table) return -1;
    task_t* child = task_create("child");
    if (!child) return -1;
    child->page_table = vmm_clone_page_table((page_table_t*)parent->page_table);
    if (!child->page_table) {
        task_delete(child->pid);
        return -1;
    }
    cow_mark_shared_pages((page_table_t*)child->page_table);
    /* File-backed MAP_SHARED aliases stay shared across fork, so the child
     * holds one reference per inherited mapping. */
    sys_mmap_retain_pages((page_table_t*)child->page_table);
    child->ring = 3;
    child->priority = parent->priority;
    child->user_stack_top = parent->user_stack_top;
    child->user_stack_base = parent->user_stack_base;
    vma_table_copy(&child->vmas, &parent->vmas);

    child->context.r15 = saved_context->r15;
    child->context.r14 = saved_context->r14;
    child->context.r13 = saved_context->r13;
    child->context.r12 = saved_context->r12;
    child->context.r11 = saved_context->r11;
    child->context.r10 = saved_context->r10;
    child->context.r9 = saved_context->r9;
    child->context.r8 = saved_context->r8;
    child->context.rbp = saved_context->rbp;
    child->context.rdi = saved_context->rdi;
    child->context.rsi = saved_context->rsi;
    child->context.rdx = saved_context->rdx;
    child->context.rcx = saved_context->rcx;
    child->context.rbx = saved_context->rbx;
    child->context.rax = 0;
    child->context.rip = saved_context->rcx;
    child->context.rflags = saved_context->r11 | 0x200;
    child->context.rsp = user_rsp_value;
    /* Inherit musl runtime state (brk/TLS/ids) */
    child->brk_base = parent->brk_base;
    child->brk_current = parent->brk_current;
    child->fs_base = parent->fs_base;
    child->uid = parent->uid;
    child->gid = parent->gid;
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
    if (status_out && prepare_user_output(status_out, sizeof(*status_out)) != 0)
        return -1;
    /* Without children there is nothing to wait for; blocking here would hang
     * the caller forever. */
    if (!parent->first_child) return -1;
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
            if (status_out) {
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

int sys_signal(int signum, void* handler, void* trampoline) {
    if (signum < 1 || signum >= 32) return -1;
    /* handler can be NULL (use default), SIG_IGN (1), or function pointer */
    return signal_register(signum, (void (*)(int))handler, trampoline);
}

int sys_pipe(int* fds) {
    if (!fds || prepare_user_output(fds, sizeof(int) * 2) != 0) return -1;
    int write_fd;
    int read_fd = pipe_create(&write_fd);
    if (read_fd < 0) return -1;
    fds[0] = read_fd;
    fds[1] = write_fd;
    return 0;
}

/* ============ File-backed MAP_SHARED support ============ */

#define MMAP_FILE_PAGES 64

typedef struct {
    int in_use;
    char path[SYSCALL_PATH_MAX];
    uint64_t file_offset;
    uint64_t paddr;
    int refcount;
    int writable;
} mmap_file_page_t;

static mmap_file_page_t mmap_file_pages[MMAP_FILE_PAGES];

static mmap_file_page_t* mmap_file_find(const char* path,
                                        uint64_t file_offset) {
    for (int i = 0; i < MMAP_FILE_PAGES; i++) {
        mmap_file_page_t* page = &mmap_file_pages[i];
        if (page->in_use && page->file_offset == file_offset &&
            strcmp(page->path, path) == 0) return page;
    }
    return NULL;
}

/* Locate the registry entry that owns a physical frame. Several virtual
 * mappings (and, after fork, several address spaces) may share one entry. */
static mmap_file_page_t* mmap_file_find_paddr(uint64_t paddr) {
    paddr &= 0x000FFFFFFFFFF000ULL;
    if (!paddr) return NULL;
    for (int i = 0; i < MMAP_FILE_PAGES; i++) {
        if (mmap_file_pages[i].in_use && mmap_file_pages[i].paddr == paddr) {
            return &mmap_file_pages[i];
        }
    }
    return NULL;
}

static mmap_file_page_t* mmap_file_add(const char* path, uint64_t file_offset,
                                       uint64_t paddr, int writable) {
    for (int i = 0; i < MMAP_FILE_PAGES; i++) {
        mmap_file_page_t* page = &mmap_file_pages[i];
        if (page->in_use) continue;
        memset(page, 0, sizeof(*page));
        page->in_use = 1;
        strlcpy(page->path, path, sizeof(page->path));
        page->file_offset = file_offset;
        page->paddr = paddr;
        page->refcount = 1;
        page->writable = writable;
        return page;
    }
    return NULL;
}

static int mmap_flush_page(mmap_file_page_t* page) {
    if (!page || !page->in_use || !page->writable) return 0;
    /* A MAP_SHARED mapping of the file's last partial page must not write the
     * zero fill beyond EOF back into the file: that silently grows it. Only
     * bytes inside the current file are persisted. */
    vfs_stat_t st;
    if (vfs_stat(page->path, &st) != 0) {
        serial_printf("[mmap] cannot stat %s to flush\n", page->path);
        return -1;
    }
    if (page->file_offset >= st.size) return 0;
    uint32_t length = 4096;
    if (st.size - page->file_offset < length) {
        length = (uint32_t)(st.size - page->file_offset);
    }
    int fd = vfs_open_mode(page->path, 2);
    if (fd < 0) {
        serial_printf("[mmap] cannot reopen %s to flush\n", page->path);
        return -1;
    }
    int written = vfs_pwrite(fd, (const void*)(page->paddr + KERNEL_BASE),
                             length, page->file_offset);
    vfs_close(fd);
    if (written != (int)length) {
        serial_printf("[mmap] short flush for %s at 0x%lx\n",
                      page->path, page->file_offset);
        return -1;
    }
    return 0;
}

static void mmap_release_file_page(mmap_file_page_t* page) {
    if (!page || !page->in_use) return;
    if (page->refcount > 1) {
        page->refcount--;
        return;
    }
    mmap_flush_page(page);
    if (paging_free_frame(page->paddr) != 0) {
        serial_puts("[mmap] failed to release shared file frame\n");
    }
    memset(page, 0, sizeof(*page));
}

/* Unmap path used by munmap and rollback: if the page aliases a shared file
 * frame, drop that reference (flushing when it was writable) before the page
 * table entry disappears. */
static void mmap_release_page_at(page_table_t* pt, uint64_t vaddr) {
    uint64_t phys = vmm_get_physical(pt, vaddr) & 0x000FFFFFFFFFF000ULL;
    if (!phys) return;
    mmap_file_page_t* page = mmap_file_find_paddr(phys);
    if (page) mmap_release_file_page(page);
}

/* Walk the user half of a page table and invoke fn for every present leaf
 * frame. Huge pages are skipped: user mappings are always installed as 4 KiB
 * pages, so a user huge page would be a bug rather than a shared mapping. */
static void mmap_walk_user_frames(page_table_t* pt,
                                  void (*fn)(uint64_t paddr)) {
    if (!pt || !pt->pml4) return;
    for (int pml4_idx = 0; pml4_idx < 256; pml4_idx++) {
        uint64_t pml4e = pt->pml4[pml4_idx];
        if (!(pml4e & PTE_PRESENT) || !(pml4e & PTE_USER)) continue;
        uint64_t* pdpt = (uint64_t*)((pml4e & 0x000FFFFFFFFFF000ULL) +
                                     KERNEL_BASE);
        for (int pdpt_idx = 0; pdpt_idx < 512; pdpt_idx++) {
            uint64_t pdpte = pdpt[pdpt_idx];
            if (!(pdpte & PTE_PRESENT) || !(pdpte & PTE_USER) ||
                (pdpte & PTE_PS)) continue;
            uint64_t* pd = (uint64_t*)((pdpte & 0x000FFFFFFFFFF000ULL) +
                                       KERNEL_BASE);
            for (int pd_idx = 0; pd_idx < 512; pd_idx++) {
                uint64_t pde = pd[pd_idx];
                if (!(pde & PTE_PRESENT) || !(pde & PTE_USER) ||
                    (pde & PTE_PS)) continue;
                uint64_t* table = (uint64_t*)((pde & 0x000FFFFFFFFFF000ULL) +
                                              KERNEL_BASE);
                for (int pt_idx = 0; pt_idx < 512; pt_idx++) {
                    uint64_t pte = table[pt_idx];
                    if ((pte & (PTE_PRESENT | PTE_USER)) !=
                        (PTE_PRESENT | PTE_USER)) continue;
                    /* Only shared file aliases are reference-counted here. */
                    if (!(pte & PTE_FILE)) continue;
                    fn(pte & 0x000FFFFFFFFFF000ULL);
                }
            }
        }
    }
}

static void mmap_retain_frame(uint64_t paddr) {
    mmap_file_page_t* page = mmap_file_find_paddr(paddr);
    if (page) page->refcount++;
}

static void mmap_release_frame(uint64_t paddr) {
    mmap_file_page_t* page = mmap_file_find_paddr(paddr);
    if (page) mmap_release_file_page(page);
}

/* fork: the child inherits every shared file alias, so take one reference per
 * inherited mapping. Teardown releases them again. */
void sys_mmap_retain_pages(void* page_table) {
    mmap_walk_user_frames((page_table_t*)page_table, mmap_retain_frame);
}

/* Address-space teardown: drop the shared file references the task still holds
 * (mappings it never munmap'd). Without this the frames and their registry
 * slots leak for the lifetime of the kernel. */
void sys_mmap_forget_pages(void* page_table) {
    mmap_walk_user_frames((page_table_t*)page_table, mmap_release_frame);
}

void sys_mmap_forget_task(struct task* task) {
    if (task && task->page_table) {
        sys_mmap_forget_pages(task->page_table);
    }
}

static int mmap_find_free_vaddr(page_table_t* pt, vma_table_t* vmas,
                                uint64_t page_len, uint64_t* out) {
    static const uint64_t mmap_base = 0x000040000000ULL; /* 4GB */
    static uint64_t mmap_hint = 0x000040000000ULL; /* 4GB */
    uint64_t candidate = (mmap_hint + 4095) & ~4095ULL;
    int restarted = 0;
    for (;;) {
        if (candidate >= 0x0000800000000000ULL ||
            page_len > 0x0000800000000000ULL - candidate) {
            /* The hint only ever moves forward, so a long-lived kernel would
             * eventually exhaust the range even with an empty address space.
             * Re-scan once from the base before reporting failure. */
            if (restarted) return -1;
            restarted = 1;
            candidate = mmap_base;
        }
        if (vma_range_overlaps(vmas, candidate, candidate + page_len)) {
            candidate = (candidate + page_len + 4095) & ~4095ULL;
            continue;
        }
        int available = 1;
        for (uint64_t offset = 0; offset < page_len; offset += 4096) {
            if (vmm_get_physical(pt, candidate + offset) != 0) {
                candidate += offset + 4096;
                available = 0;
                break;
            }
        }
        if (available) break;
    }
    *out = candidate;
    mmap_hint = candidate + page_len;
    return 0;
}

/* mmap: anonymous mappings allocate zeroed frames; file-backed MAP_SHARED
 * mappings share one physical frame per (path, page offset) and write changes
 * back on msync/munmap. File-backed MAP_PRIVATE mappings get private copies
 * loaded from the descriptor and are never written back. Every mapping is
 * recorded in the task VMA table so partial munmap, grow-down faults, and
 * fork inheritance have a consistent policy view. */
void* sys_mmap(void* addr, uint64_t len, int prot, int flags, int fd,
               int64_t offset) {
    const int file_backed = (flags & MAP_ANONYMOUS) == 0;
    const int supported_flags = MAP_SHARED | MAP_PRIVATE | MAP_ANONYMOUS |
                                MAP_FIXED | MAP_FIXED_NOREPLACE |
                                MAP_GROWSDOWN;
    const int mapping_type = flags & (MAP_SHARED | MAP_PRIVATE);

    /* Enforce user W^X: a writable page must not also be executable. */
    if ((prot & PROT_WRITE) && (prot & PROT_EXEC)) {
        serial_puts("[mmap] Rejecting writable+executable mapping (W^X)\n");
        return MAP_FAILED;
    }
    if (flags & ~supported_flags) return MAP_FAILED;
    if (mapping_type == (MAP_SHARED | MAP_PRIVATE)) return MAP_FAILED;
    /* Grow-down needs anonymous zero-fill demand pages below the region. */
    if ((flags & MAP_GROWSDOWN) &&
        ((flags & MAP_ANONYMOUS) == 0 || (flags & MAP_SHARED))) {
        return MAP_FAILED;
    }

    if (len == 0 || len > UINT64_MAX - 4095 ||
        ((flags & MAP_FIXED) && !addr)) return MAP_FAILED;

    /* Align length to page size */
    uint64_t page_len = (len + 4095) & ~4095ULL;
    if (page_len == 0) return MAP_FAILED;

    char file_path[SYSCALL_PATH_MAX];
    uint64_t file_size = 0;
    const int shared_file = file_backed && (flags & MAP_SHARED);
    if (file_backed) {
        if (mapping_type == 0 || fd < 0 || offset < 0 ||
            ((uint64_t)offset & 4095) != 0) {
            serial_puts("[mmap] file mapping needs MAP_SHARED or MAP_PRIVATE\n");
            return MAP_FAILED;
        }
        if (!vfs_fd_is_readable(fd)) return MAP_FAILED;
        if (shared_file && (prot & PROT_WRITE) && !vfs_fd_is_writable(fd)) {
            serial_puts("[mmap] writable mapping needs a writable fd\n");
            return MAP_FAILED;
        }
        vfs_stat_t st;
        if ((shared_file && vfs_fd_path(fd, file_path, sizeof(file_path)) != 0) ||
            vfs_fstat(fd, &st) != 0) return MAP_FAILED;
        file_size = st.size;
    } else if (fd != -1 || offset != 0) {
        return MAP_FAILED;
    }

    task_t* current = task_current();
    if (!current || !current->page_table) return MAP_FAILED;
    page_table_t* pt = (page_table_t*)current->page_table;

    /* Determine virtual address */
    uint64_t vaddr;
    if (addr && (flags & MAP_FIXED)) {
        vaddr = (uint64_t)addr;
        if ((vaddr & 4095ULL) != 0 ||
            vaddr >= 0x0000800000000000ULL ||
            page_len > 0x0000800000000000ULL - vaddr) {
            return MAP_FAILED;
        }
        int occupied = 0;
        for (uint64_t v = vaddr; v < vaddr + page_len; v += 4096) {
            if (vmm_get_physical(pt, v) != 0) {
                occupied = 1;
                break;
            }
        }
        int vma_overlap = vma_range_overlaps(&current->vmas, vaddr,
                                             vaddr + page_len);
        if ((flags & MAP_FIXED_NOREPLACE) && (occupied || vma_overlap)) {
            return MAP_FAILED;
        }
        if (vma_overlap &&
            vma_remove_range(&current->vmas, vaddr, vaddr + page_len) != 0) {
            return MAP_FAILED;
        }
        if (occupied) {
            /* POSIX MAP_FIXED replaces what is already there. Release shared
             * file references before the page table entries disappear. */
            for (uint64_t v = vaddr; v < vaddr + page_len; v += 4096) {
                if (!vmm_is_user_accessible(pt, v)) continue;
                mmap_release_page_at(pt, v);
                vmm_unmap_page(pt, v);
            }
        }
    } else {
        int used_hint = 0;
        if (addr) {
            uint64_t hint = (uint64_t)addr & ~4095ULL;
            if (hint >= 0x10000ULL &&
                hint < 0x0000800000000000ULL &&
                page_len <= 0x0000800000000000ULL - hint &&
                !vma_range_overlaps(&current->vmas, hint, hint + page_len)) {
                used_hint = 1;
                for (uint64_t offset = 0; offset < page_len; offset += 4096) {
                    if (vmm_get_physical(pt, hint + offset) != 0) {
                        used_hint = 0;
                        break;
                    }
                }
            }
            if (used_hint) vaddr = hint;
        }
        if (!used_hint &&
            mmap_find_free_vaddr(pt, &current->vmas, page_len, &vaddr) != 0) {
            return MAP_FAILED;
        }
    }

    /* Determine page protection flags */
    uint64_t pte_flags = PTE_PRESENT | PTE_USER;
    if (prot & PROT_WRITE) pte_flags |= PTE_WRITE;
    if (!(prot & PROT_EXEC)) pte_flags |= PAGE_NX;

    uint64_t v = vaddr;
    for (; v < vaddr + page_len; v += 4096) {
        uint64_t paddr = 0;
        mmap_file_page_t* file_page = NULL;
        int new_file_page = 0;

        if (shared_file) {
            uint64_t file_offset = (uint64_t)offset + (v - vaddr);
            file_page = mmap_file_find(file_path, file_offset);
            if (file_page) {
                paddr = file_page->paddr;
                file_page->refcount++;
                if (prot & PROT_WRITE) file_page->writable = 1;
            } else {
                paddr = paging_alloc_frame();
                if (!paddr) goto rollback;
                memset((void*)(paddr + KERNEL_BASE), 0, 4096);
                if (file_offset < file_size) {
                    uint64_t want = file_size - file_offset;
                    if (want > 4096) want = 4096;
                    int n = vfs_pread(fd, (void*)(paddr + KERNEL_BASE),
                                      (uint32_t)want, file_offset);
                    if (n != (int)want) {
                        paging_free_frame(paddr);
                        goto rollback;
                    }
                }
                file_page = mmap_file_add(file_path, file_offset, paddr,
                                          (prot & PROT_WRITE) != 0);
                if (!file_page) {
                    serial_puts("[mmap] shared file-page registry full\n");
                    paging_free_frame(paddr);
                    goto rollback;
                }
                new_file_page = 1;
            }
        } else {
            paddr = paging_alloc_frame();
            if (!paddr) goto rollback;
            memset((void*)(paddr + KERNEL_BASE), 0, 4096);
            if (file_backed) {
                uint64_t file_offset = (uint64_t)offset + (v - vaddr);
                if (file_offset < file_size) {
                    uint64_t want = file_size - file_offset;
                    if (want > 4096) want = 4096;
                    int n = vfs_pread(fd, (void*)(paddr + KERNEL_BASE),
                                      (uint32_t)want, file_offset);
                    if (n != (int)want) {
                        paging_free_frame(paddr);
                        goto rollback;
                    }
                }
            }
        }

        int map_rc = shared_file
                         ? vmm_map_shared_page(pt, v, paddr, pte_flags)
                         : vmm_map_page(pt, v, paddr, pte_flags);
        if (map_rc != 0) {
            if (shared_file) {
                if (new_file_page) {
                    mmap_release_file_page(mmap_file_find(
                        file_path, (uint64_t)offset + (v - vaddr)));
                } else {
                    mmap_release_file_page(file_page);
                }
            } else if (paging_free_frame(paddr) != 0) {
                serial_puts("[syscall] Failed to release unmapped mmap frame\n");
            }
            goto rollback;
        }
    }

    int vma_flags = flags & (MAP_SHARED | MAP_PRIVATE | MAP_ANONYMOUS |
                             MAP_GROWSDOWN);
    if (vma_add(&current->vmas, vaddr, vaddr + page_len, prot, vma_flags,
                file_backed ? (uint64_t)offset : 0) != 0) {
        serial_puts("[mmap] VMA table full\n");
        goto rollback;
    }
    return (void*)vaddr;

rollback:
    for (uint64_t rollback = vaddr; rollback < v; rollback += 4096) {
        if (shared_file) mmap_release_page_at(pt, rollback);
        vmm_unmap_page(pt, rollback);
    }
    return MAP_FAILED;
}

int sys_munmap(void* addr, uint64_t len) {
    if (!addr || len == 0) return -1;

    uint64_t vaddr = (uint64_t)addr;
    if (vaddr >= 0x0000800000000000ULL ||
        len > 0x0000800000000000ULL - vaddr ||
        len > UINT64_MAX - vaddr - 4095) return -1;

    /* Align to page boundaries */
    uint64_t start = vaddr & ~4095ULL;
    uint64_t end = (vaddr + len + 4095) & ~4095ULL;

    task_t* current = task_current();
    if (!current || !current->page_table) return -1;

    if (vma_remove_range(&current->vmas, start, end) != 0) return -1;

    page_table_t* pt = (page_table_t*)current->page_table;

    for (uint64_t v = start; v < end; v += 4096) {
        if (vmm_is_user_accessible(pt, v)) {
            mmap_release_page_at(pt, v);
            vmm_unmap_page(pt, v);
        }
    }

    return 0;
}

/* Write back dirty MAP_SHARED pages in the range. The filesystem commits
 * synchronously, so a successful flush is durable when the fd write returns.
 * MS_ASYNC is treated as MS_SYNC: there is no writeback daemon to defer to. */
int sys_msync(void* addr, uint64_t len, int flags) {
    (void)flags;
    if (!addr || len == 0) return -1;

    uint64_t vaddr = (uint64_t)addr;
    if (vaddr >= 0x0000800000000000ULL ||
        len > 0x0000800000000000ULL - vaddr ||
        len > UINT64_MAX - vaddr - 4095) return -1;

    uint64_t start = vaddr & ~4095ULL;
    uint64_t end = (vaddr + len + 4095) & ~4095ULL;

    task_t* current = task_current();
    if (!current || !current->page_table) return -1;
    page_table_t* pt = (page_table_t*)current->page_table;

    for (uint64_t v = start; v < end; v += 4096) {
        uint64_t phys = vmm_get_physical(pt, v) & 0x000FFFFFFFFFF000ULL;
        if (!phys) continue;
        mmap_file_page_t* page = mmap_file_find_paddr(phys);
        if (page && mmap_flush_page(page) != 0) return -1;
    }

    return 0;
}

/* ============ Job Control Syscalls ============ */

uint32_t sys_setsid(void) {
    task_t* current = task_current();
    if (!current) return 0;
    
    /* If already a session leader, fail */
    if (current->sid == current->pid) {
        return 0;
    }
    
    /* Create new session */
    current->sid = current->pid;
    current->pgid = current->pid;
    
    /* Detach from controlling terminal */
    current->tty_fd = -1;
    
    serial_printf("[syscall] setsid: pid=%u, new sid=%u, new pgid=%u\n", 
                  current->pid, current->sid, current->pgid);
    
    return current->sid;
}

int sys_setpgid(uint32_t pid, uint32_t pgid) {
    task_t* current = task_current();
    if (!current) return -1;
    task_t* target = task_get(pid ? pid : current->pid);
    if (!target) return -1;

    /* Only allow setting pgid for self or children */
    if (target != current && target->parent != current) {
        return -1;
    }

    /* pgid must be in the same session as the target/current process. */
    if (target->sid != current->sid) {
        return -1;
    }

    /* If pgid is 0, use target's pid */
    if (pgid == 0) {
        pgid = target->pid;
    } else if (pgid != target->pid && pgid != current->pid) {
        /* A nonzero pgid must name an existing process group leader in the
         * same session. */
        task_t* group = task_get(pgid);
        if (!group || group->sid != current->sid) return -1;
    }

    target->pgid = pgid;
    
    serial_printf("[syscall] setpgid: pid=%u, pgid=%u\n", target->pid, target->pgid);
    
    return 0;
}

uint32_t sys_getpgid(uint32_t pid) {
    task_t* current = task_current();
    if (!current) return 0;
    task_t* target = task_get(pid ? pid : current->pid);
    if (!target) return 0;
    
    return target->pgid;
}

uint32_t sys_tcgetpgrp(int fd) {
    task_t* current = task_current();
    if (!current) return 0;
    
    /* Check if fd is the controlling terminal */
    if (current->tty_fd != fd) {
        return 0;
    }
    
    return current->pgid;
}

int sys_tcsetpgrp(int fd, uint32_t pgid) {
    task_t* current = task_current();
    if (!current) return -1;
    
    /* Check if fd is the controlling terminal */
    if (current->tty_fd != fd) {
        return -1;
    }
    
    /* pgid must be in the same session */
    task_t* target = task_get(pgid);
    if (!target || target->sid != current->sid) {
        return -1;
    }
    
    current->pgid = pgid;
    
    serial_printf("[syscall] tcsetpgrp: fd=%d, pgid=%u\n", fd, pgid);
    
    return 0;
}

/* ============ Dynamic Linking Syscalls ============ */

int sys_mprotect(void* addr, uint64_t len, int prot) {
    if (!addr || len == 0) return -1;

    /* Enforce user W^X: reject requests that make a range writable and
     * executable at the same time. */
    if ((prot & PROT_WRITE) && (prot & PROT_EXEC)) {
        serial_puts("[mprotect] Rejecting writable+executable request (W^X)\n");
        return -1;
    }

    uint64_t vaddr = (uint64_t)addr;
    if (vaddr >= 0x0000800000000000ULL ||
        len > 0x0000800000000000ULL - vaddr ||
        len > UINT64_MAX - vaddr - 4095) return -1;
    
    /* Align to page boundaries */
    uint64_t start = vaddr & ~4095ULL;
    uint64_t end = (vaddr + len + 4095) & ~4095ULL;
    
    task_t* current = task_current();
    if (!current || !current->page_table) return -1;
    
    page_table_t* pt = (page_table_t*)current->page_table;
    
    if (prot & ~(PROT_READ | PROT_WRITE | PROT_EXEC)) return -1;

    /* Every page in the range must belong to a recorded mapping and be
     * present. Compute the new VMA table first so a full table cannot leave
     * PTE permissions and VMA policy out of sync. */
    for (uint64_t v = start; v < end; v += 4096) {
        if (!vma_find(&current->vmas, v) || !vmm_is_user_accessible(pt, v)) {
            return -1;
        }
    }
    vma_table_t updated_vmas = current->vmas;
    if (vma_protect_range(&updated_vmas, start, end, prot) != 0) return -1;

    uint64_t pte_flags = PTE_PRESENT | PTE_USER;
    if (prot & PROT_WRITE) pte_flags |= PTE_WRITE;
    if ((prot & PROT_EXEC) == 0) pte_flags |= PAGE_NX;
    
    for (uint64_t v = start; v < end; v += 4096) {
        if (vmm_protect_user_page(pt, v, pte_flags) != 0) return -1;
        if (prot & PROT_WRITE) {
            /* A shared file page that becomes writable only now must still be
             * written back on msync/munmap. */
            uint64_t phys = vmm_get_physical(pt, v) & 0x000FFFFFFFFFF000ULL;
            mmap_file_page_t* page = mmap_file_find_paddr(phys);
            if (page) page->writable = 1;
        }
    }
    current->vmas = updated_vmas;
    return 0;
}

void* sys_dlopen(const char* filename, int flags) {
    if (!filename) return NULL;
    char path[SYSCALL_PATH_MAX];
    strlcpy(path, filename, sizeof(path));
    serial_printf("[syscall] dlopen: %s\n", path);
    return dynlink_open(task_current(), path, flags);
}

void* sys_dlsym(void* handle, const char* symbol) {
    if (!symbol) return NULL;
    char name[SYSCALL_PATH_MAX];
    strlcpy(name, symbol, sizeof(name));
    serial_printf("[syscall] dlsym: handle=%p, symbol=%s\n", handle, name);
    return dynlink_sym(task_current(), handle, name);
}

int sys_dlclose(void* handle) {
    serial_puts("[syscall] dlclose\n");
    return dynlink_close(task_current(), handle);
}

/* ============ Capability IPC Syscalls ============ */

int sys_cap_create(uint32_t obj_type, uint32_t rights) {
    task_t* current = task_current();
    if (!current || !current->cap_table) return -1;
    
    capability_t cap = {0};
    
    if (obj_type == CAP_OBJ_ENDPOINT) {
        cap = cap_endpoint_create(rights);
    } else {
        serial_printf("[syscall] cap_create: unknown obj_type %u\n", obj_type);
        return -1;
    }
    
    if (cap.obj_id == 0) return -1;
    
    int slot = cap_install(current, cap, obj_type);
    if (slot < 0) return -1;
    
    serial_printf("[syscall] cap_create: obj_type=%u, rights=0x%x, slot=%d\n", 
                  obj_type, rights, slot);
    
    return slot; /* Return user handle (slot index) */
}

int sys_cap_grant(int cap_handle, uint32_t rights, int target_pid, int target_slot) {
    task_t* current = task_current();
    if (!current || !current->cap_table) return -1;
    
    int slot = cap_slot_from_handle(current, cap_handle);
    if (slot < 0) return -1;
    
    capability_t cap = cap_get(current, slot);
    if (cap.obj_id == 0) return -1;
    
    /* Check GRANT right */
    if (!cap_check_rights(cap, CAP_RIGHT_GRANT)) {
        return -1;
    }
    
    /* Create granted capability with reduced rights */
    capability_t granted = cap;
    granted.rights &= rights;
    
    if (target_pid == 0) {
        /* Grant to self (copy) */
        int new_slot = cap_copy(current, slot, target_slot);
        return new_slot;
    } else {
        /* Grant to another task */
        task_t* target = task_get((uint32_t)target_pid);
        if (!target || !target->cap_table) return -1;
        
        int new_slot = cap_transfer(current, target, slot, target_slot);
        return new_slot;
    }
}

int sys_cap_revoke(int cap_handle) {
    task_t* current = task_current();
    if (!current || !current->cap_table) return -1;
    
    int slot = cap_slot_from_handle(current, cap_handle);
    if (slot < 0) return -1;
    
    return cap_revoke(current, slot);
}

int sys_ipc_send(int cap_handle, void* msg) {
    task_t* current = task_current();
    if (!current || !current->cap_table) return -1;
    
    int slot = cap_slot_from_handle(current, cap_handle);
    if (slot < 0) return -1;
    
    capability_t cap = cap_get(current, slot);
    if (cap.obj_id == 0) return -1;
    
    /* Validate user pointer */
    if (!is_user_ptr(msg, sizeof(ipc_message_t))) return -1;
    ipc_message_t message;
    memcpy(&message, msg, sizeof(message));
    return ipc_send_msg(cap, &message);
}

int sys_ipc_recv(int cap_handle, void* msg) {
    task_t* current = task_current();
    if (!current || !current->cap_table) return -1;
    
    int slot = cap_slot_from_handle(current, cap_handle);
    if (slot < 0) return -1;
    
    capability_t cap = cap_get(current, slot);
    if (cap.obj_id == 0) return -1;
    
    /* Validate user pointer */
    if (prepare_user_output(msg, sizeof(ipc_message_t)) != 0) return -1;

    ipc_message_t message = {0};
    int rc = ipc_recv_msg(cap, &message);
    if (rc != 0) return rc;
    return safe_memcpy(msg, sizeof(ipc_message_t), &message, sizeof(uint64_t));
}

int sys_ipc_call(int cap_handle, void* request, void* reply) {
    task_t* current = task_current();
    if (!current || !current->cap_table) return -1;
    
    int slot = cap_slot_from_handle(current, cap_handle);
    if (slot < 0) return -1;
    
    capability_t cap = cap_get(current, slot);
    if (cap.obj_id == 0) return -1;
    
    /* Validate user pointers */
    if (!is_user_ptr(request, sizeof(ipc_message_t))) return -1;
    if (prepare_user_output(reply, sizeof(ipc_message_t)) != 0) return -1;

    ipc_message_t request_copy;
    ipc_message_t reply_copy = {0};
    memcpy(&request_copy, request, sizeof(request_copy));
    int rc = ipc_call(cap, &request_copy, &reply_copy);
    if (rc != 0) return rc;
    return safe_memcpy(reply, sizeof(ipc_message_t), &reply_copy, sizeof(uint64_t));
}

int sys_ipc_notify(int cap_handle, uint32_t badge) {
    task_t* current = task_current();
    if (!current || !current->cap_table) return -1;

    int slot = cap_slot_from_handle(current, cap_handle);
    if (slot < 0) return -1;

    capability_t cap = cap_get(current, slot);
    if (cap.obj_id == 0) return -1;

    return ipc_notify(cap, badge);
}

/* ============ musl port syscalls ============ */

#define MUSL_BRK_BASE 0x0000000000800000ULL /* 8MB: above static load @0x400000 */
#define MUSL_BRK_MAX  0x0000000004000000ULL /* 64MB cap for phase 1 */

void* sys_brk(void* addr) {
    task_t* current = task_current();
    if (!current || !current->page_table) return (void*)-1;

    if (current->brk_base == 0) {
        current->brk_base = MUSL_BRK_BASE;
        current->brk_current = MUSL_BRK_BASE;
    }

    uint64_t req = (uint64_t)addr;
    if (req == 0) return (void*)current->brk_current; /* brk(0) query */
    if (req < current->brk_base) return (void*)current->brk_current;
    if (req > MUSL_BRK_MAX) return (void*)current->brk_current;

    page_table_t* pt = (page_table_t*)current->page_table;
    if (req > current->brk_current) {
        /* Grow: map new pages */
        uint64_t start = (current->brk_current + 4095) & ~4095ULL;
        uint64_t end = (req + 4095) & ~4095ULL;
        for (uint64_t v = start; v < end; v += 4096) {
            if (vmm_is_user_accessible(pt, v)) {
                for (uint64_t rollback = start; rollback < v; rollback += 4096) {
                    vmm_unmap_page(pt, rollback);
                }
                return (void*)current->brk_current;
            }
            uint64_t paddr = paging_alloc_frame();
            if (!paddr) {
                for (uint64_t rollback = start; rollback < v; rollback += 4096) {
                    vmm_unmap_page(pt, rollback);
                }
                return (void*)current->brk_current;
            }
            uint64_t flags = PTE_PRESENT | PTE_USER | PTE_WRITE | PAGE_NX;
            if (vmm_map_page(pt, v, paddr, flags) != 0) {
                if (paging_free_frame(paddr) != 0) {
                    serial_puts("[syscall] Failed to release unmapped brk frame\n");
                }
                for (uint64_t rollback = start; rollback < v; rollback += 4096) {
                    vmm_unmap_page(pt, rollback);
                }
                return (void*)current->brk_current;
            }
            memset((void*)(paddr + KERNEL_BASE), 0, 4096);
        }
    } else if (req < current->brk_current) {
        /* Shrink: unmap pages above req */
        uint64_t start = (req + 4095) & ~4095ULL;
        uint64_t end = (current->brk_current + 4095) & ~4095ULL;
        for (uint64_t v = start; v < end; v += 4096) {
            if (vmm_is_user_accessible(pt, v)) {
                vmm_unmap_page(pt, v);
            }
        }
    }
    current->brk_current = req;
    return (void*)req;
}

#define MSR_FS_BASE 0xC0000100

static inline void musl_wrmsr(uint32_t msr, uint64_t value) {
    uint32_t low = value & 0xFFFFFFFF;
    uint32_t high = (value >> 32) & 0xFFFFFFFF;
    __asm__ __volatile__("wrmsr" : : "c"(msr), "a"(low), "d"(high));
}

int sys_arch_prctl(int code, uint64_t addr) {
    task_t* current = task_current();
    if (!current) return -1;
    switch (code) {
        case ARCH_SET_FS:
            if (addr >= KERNEL_BASE) return -1;
            current->fs_base = addr;
            musl_wrmsr(MSR_FS_BASE, addr);
            serial_printf("[syscall] arch_prctl SET_FS=0x%lx (pid %u)\n",
                          addr, current->pid);
            return 0;
        case ARCH_GET_FS:
            if (prepare_user_output((void*)addr, sizeof(uint64_t)) != 0) return -1;
            *(uint64_t*)addr = current->fs_base;
            return 0;
        case ARCH_SET_GS:
        case ARCH_GET_GS:
            /* GS unused in phase 1; report not supported */
            return -1;
        default:
            return -1;
    }
}

int sys_openat(int dirfd, const char* path, int flags, int mode) {
    /* Phase 1: only AT_FDCWD (relative resolution deferred). */
    if (dirfd != AT_FDCWD && dirfd >= 0) {
        serial_puts("[syscall] openat: non-FDCWD dirfd not supported\n");
        return -1;
    }
    if (!path) return -1;
    /* Minimal POSIX open flags needed by the console userland.  Append and
     * nonblocking semantics are not implemented; reject them explicitly. */
    const int access = flags & 3;
    const int supported = 3 | 0x40 | 0x200;
    if ((access != 0 && access != 1 && access != 2) ||
        (flags & ~supported) != 0) return -1;
    if ((flags & 0x200) && access == 0) return -1; /* O_TRUNC needs write */
    if (flags & 0x40) {
        vfs_stat_t st;
        if (vfs_stat(path, &st) != 0 &&
            vfs_create(path, VFS_TYPE_FILE | (uint32_t)(mode & 0777)) != 0) {
            return -1;
        }
    }
    int fd = vfs_open_mode(path, access);
    if (fd < 0) return -1;
    /* O_TRUNC is a no-op on character devices (e.g. /dev/null); it must not be
     * routed into the block-filesystem truncate path. */
    if ((flags & 0x200) && !devfs_is_device(path) && vfs_truncate(path, 0) != 0) {
        vfs_close(fd);
        return -1;
    }
    return fd;
}

int64_t sys_lseek(int fd, int64_t offset, int whence) {
    if (whence < 0 || whence > 2) return -1;
    return vfs_lseek(fd, offset, whence);
}

int sys_fstat(int fd, void* user_stat) {
    if (!user_stat || prepare_user_output(user_stat, sizeof(vfs_stat_t)) != 0) return -1;
    vfs_stat_t st;
    if (vfs_fstat(fd, &st) != 0) return -1;
    if (safe_memcpy(user_stat, sizeof(vfs_stat_t), &st, sizeof(vfs_stat_t)) != 0) return -1;
    return 0;
}

void sys_exit_group(int code) {
    /* Phase 1: single-threaded, same as exit. */
    sys_exit(code);
}

int sys_set_tid_address(int* tidptr) {
    task_t* current = task_current();
    if (!current) return -1;
    if (tidptr && prepare_user_output(tidptr, sizeof(*tidptr)) != 0) return -1;
    current->tid_address = tidptr;
    /* Linux returns the PID (TID). */
    return (int)current->pid;
}

struct novatos_timespec { int64_t tv_sec; int64_t tv_nsec; };

/* Clock IDs shared with the user ABI. CLOCK_REALTIME reads the boot-anchored
 * RTC wall clock; the monotonic IDs read the 100 Hz tick counter. */
#define NOVAT_CLOCK_REALTIME       0
#define NOVAT_CLOCK_MONOTONIC      1
#define NOVAT_CLOCK_MONOTONIC_RAW  4
#define NOVAT_CLOCK_BOOTTIME       7

int sys_clock_gettime(int clk_id, void* user_ts) {
    if (!user_ts || prepare_user_output(user_ts, sizeof(struct novatos_timespec)) != 0) return -1;

    uint64_t ns;
    if (clk_id == NOVAT_CLOCK_REALTIME) {
        if (!time_realtime_valid() || time_realtime_ns(&ns) != 0) return -1;
    } else if (clk_id == NOVAT_CLOCK_MONOTONIC ||
               clk_id == NOVAT_CLOCK_MONOTONIC_RAW ||
               clk_id == NOVAT_CLOCK_BOOTTIME) {
        ns = time_monotonic_ns();
    } else {
        return -1;
    }

    struct novatos_timespec ts;
    ts.tv_sec = (int64_t)(ns / 1000000000ULL);
    ts.tv_nsec = (int64_t)(ns % 1000000000ULL);
    if (safe_memcpy(user_ts, sizeof(ts), &ts, sizeof(ts)) != 0) return -1;
    return 0;
}

int sys_nanosleep(const void* req, void* rem) {
    if (!req || !is_user_ptr(req, sizeof(struct novatos_timespec))) return -1;
    struct novatos_timespec rq;
    memcpy(&rq, req, sizeof(rq));
    if (rq.tv_sec < 0 || rq.tv_nsec < 0 || rq.tv_nsec >= 1000000000) return -1;
    uint64_t seconds = (uint64_t)rq.tv_sec;
    if (seconds > UINT32_MAX / 1000U) return -1;
    uint64_t ms = seconds * 1000;
    uint64_t fractional_ms = ((uint64_t)rq.tv_nsec + 999999) / 1000000;
    if (ms > UINT32_MAX - fractional_ms) return -1;
    ms += fractional_ms;

    if (rem && prepare_user_output(rem, sizeof(struct novatos_timespec)) != 0) return -1;
    if (ms > 0) timer_sleep_ms((uint32_t)ms);
    else sys_yield();
    if (rem) {
        struct novatos_timespec zero = {0, 0};
        if (safe_memcpy(rem, sizeof(zero), &zero, sizeof(zero)) != 0) return -1;
    }
    return 0;
}

int sys_rt_sigaction(int signum, const void* act, void* oldact, uint64_t sigsetsize) {
    (void)sigsetsize;
    if (signum < 1 || signum >= 32) return -1;
    /* musl passes struct sigaction; phase 1 only extracts handler.
     * Layout: handler at offset 0 (8 bytes on x86_64). */
    if (oldact && prepare_user_output(oldact, 8) != 0) return -1;
    if (act && !is_user_ptr(act, 8)) return -1;
    if (oldact) {
        void* cur = NULL;
        task_t* t = task_current();
        if (t) cur = t->signal_handlers[signum];
        if (safe_memcpy(oldact, 8, &cur, 8) != 0) return -1;
    }
    if (act) {
        void* handler = NULL;
        memcpy(&handler, act, 8);
        task_t* current = task_current();
        return sys_signal(signum, handler,
                          current ? current->signal_trampoline : NULL);
    }
    return 0;
}

int sys_rt_sigprocmask(int how, const void* set, void* oldset, uint64_t sigsetsize) {
    (void)how; (void)sigsetsize;
    if (set && !is_user_ptr(set, 8)) return -1;
    if (oldset && prepare_user_output(oldset, 8) != 0) return -1;
    /* Phase 1: no signal masking; report empty old mask. */
    if (oldset) {
        uint64_t zero = 0;
        if (safe_memcpy(oldset, 8, &zero, 8) != 0) return -1;
    }
    return 0;
}

/* Minimal tty window-size ioctl (Linux-compatible TIOCGWINSZ = 0x5413).
 * Unknown requests are rejected without logging on every call. */
struct novatos_winsize {
    uint16_t ws_row;
    uint16_t ws_col;
    uint16_t ws_xpixel;
    uint16_t ws_ypixel;
};
#define NOVAT_TIOCGWINSZ 0x5413u

int sys_ioctl(int fd, uint64_t request, void* argp) {
    if (fd < 0) return -1;
    if (fd > 2) {
        /* Reject ioctls on descriptors that are not open (devices/pipes). */
        char path[SYSCALL_PATH_MAX];
        if (vfs_fd_path(fd, path, sizeof(path)) != 0) return -1;
    }
    if (request == NOVAT_TIOCGWINSZ) {
        if (!argp) return -1;
        if (fd > 2) {
            char path[SYSCALL_PATH_MAX];
            if (vfs_fd_path(fd, path, sizeof(path)) != 0 ||
                strncmp(path, "/dev/tty", 8) != 0) return -1;
        }
        if (prepare_user_output(argp, sizeof(struct novatos_winsize)) != 0)
            return -1;
        struct novatos_winsize ws = {
            .ws_row = 25, .ws_col = 80, .ws_xpixel = 0, .ws_ypixel = 0
        };
        if (safe_memcpy(argp, sizeof(ws), &ws, sizeof(ws)) != 0) return -1;
        return 0;
    }
    /* Phase 1/2 unsupported request: ENOTTY-like failure. */
    return -1;
}

int sys_access(const char* path, int mode) {
    if (!path || mode < 0 || (mode & ~7)) return -1;
    vfs_stat_t st;
    if (vfs_stat(path, &st) != 0) return -1;
    if (mode == 0) return 0; /* F_OK: existence checked above */

    task_t* current = task_current();
    if (!current || current->uid == 0) {
        /* Trusted-console root model: root may read/write any existing node,
         * but execute still requires at least one execute bit to be set. */
        if ((mode & 1) && !(st.mode & 0111U)) return -1;
        return 0;
    }
    uint32_t perm;
    if (current->uid == st.uid) perm = (st.mode >> 6) & 7U;
    else if (current->gid == st.gid) perm = (st.mode >> 3) & 7U;
    else perm = st.mode & 7U;
    return ((uint32_t)mode & perm) == (uint32_t)mode ? 0 : -1;
}

int sys_dup(int oldfd) {
    return vfs_dup(oldfd);
}

int sys_dup2(int oldfd, int newfd) {
    return vfs_dup2(oldfd, newfd);
}

int sys_futex(uint32_t* uaddr, int op, uint32_t val, const void* timeout,
              uint32_t* uaddr2, uint32_t val3) {
    /* Phase 1 single-threaded support: FUTEX_WAIT checks the expected value
     * and yields (or sleeps through a validated timeout); FUTEX_WAKE is a
     * no-op. All pointer arguments and flags are validated so a bad futex
     * address cannot be dereferenced. */
    if ((op & ~(0xF | 0x80)) != 0) return -1; /* only PRIVATE flag allowed */
    int cmd = op & 0xF;
    if (cmd != 0 && cmd != 1) return -1;
    if (!uaddr || !is_user_ptr(uaddr, sizeof(uint32_t))) return -1;

    if (cmd == 1) {
        if (timeout || uaddr2 || val3) return -1;
        return 0; /* FUTEX_WAKE: nothing to wake in single-threaded model */
    }
    if (uaddr2 || val3) return -1;
    uint32_t current_val = 0;
    memcpy(&current_val, uaddr, sizeof(current_val));
    if (current_val != val) return -1; /* EAGAIN-like: value changed */
    if (timeout) {
        struct novatos_timespec ts;
        if (!is_user_ptr(timeout, sizeof(ts))) return -1;
        memcpy(&ts, timeout, sizeof(ts));
        if (ts.tv_sec < 0 || ts.tv_nsec < 0 || ts.tv_nsec >= 1000000000) {
            return -1;
        }
        uint64_t seconds = (uint64_t)ts.tv_sec;
        if (seconds > UINT32_MAX / 1000U) return -1;
        uint64_t ms = seconds * 1000U;
        uint64_t frac = ((uint64_t)ts.tv_nsec + 999999) / 1000000;
        if (ms > UINT32_MAX - frac) return -1;
        ms += frac;
        /* A ring-3 syscall that sleeps/yields resumes at the instruction
         * after syscall with task->syscall_retval in RAX. Publish the
         * timeout result before scheduling so the user sees -1, not the
         * default 0. */
        task_t* current = task_current();
        if (current) current->syscall_retval = (uint64_t)-1;
        if (ms > 0) timer_sleep_ms((uint32_t)ms);
        else sys_yield();
        return -1; /* timed out: no waker in the single-threaded model */
    }
    sys_yield();
    return 0;
}

int sys_uname(void* user_buf) {
    /* struct utsname: 6 x 65-byte fields = 390 bytes */
    if (!user_buf || prepare_user_output(user_buf, 390) != 0) return -1;
    char buf[390];
    memset(buf, 0, sizeof(buf));
    strncpy(buf + 0*65, "NovaT_OS", 65);
    strncpy(buf + 1*65, "novatos", 65);
    strncpy(buf + 2*65, "0.2.0-musl", 65);
    strncpy(buf + 3*65, "#1 NovaT_OS musl-port", 65);
    strncpy(buf + 4*65, "x86_64", 65);
    strncpy(buf + 5*65, "x86_64", 65);
    if (safe_memcpy(user_buf, 390, buf, sizeof(buf)) != 0) return -1;
    return 0;
}

typedef struct { void* iov_base; uint64_t iov_len; } novatos_iovec_t;

int64_t sys_readv(int fd, const void* iov, int iovcnt) {
    if (iovcnt < 0 || iovcnt > 32) return -1;
    if (!is_user_ptr(iov, (uint64_t)iovcnt * sizeof(novatos_iovec_t))) return -1;
    int64_t total = 0;
    for (int i = 0; i < iovcnt; i++) {
        novatos_iovec_t vec;
        memcpy(&vec, (const uint8_t*)iov + i * sizeof(vec), sizeof(vec));
        if (vec.iov_len == 0) continue;
        if (vec.iov_len > 0x7FFFFFFFULL) return (total > 0) ? total : -1;
        if (!is_user_ptr(vec.iov_base, vec.iov_len)) return -1;
        int n = sys_read(fd, (char*)vec.iov_base, (int)vec.iov_len);
        if (n < 0) return (total > 0) ? total : -1;
        total += n;
        if ((uint64_t)n < vec.iov_len) break; /* short read */
    }
    return total;
}

int64_t sys_writev(int fd, const void* iov, int iovcnt) {
    if (iovcnt < 0 || iovcnt > 32) return -1;
    if (!is_user_ptr(iov, (uint64_t)iovcnt * sizeof(novatos_iovec_t))) return -1;
    int64_t total = 0;
    for (int i = 0; i < iovcnt; i++) {
        novatos_iovec_t vec;
        memcpy(&vec, (const uint8_t*)iov + i * sizeof(vec), sizeof(vec));
        if (vec.iov_len == 0) continue;
        if (vec.iov_len > 0x7FFFFFFFULL) return (total > 0) ? total : -1;
        if (!is_user_ptr(vec.iov_base, vec.iov_len)) return -1;
        int n = sys_write(fd, (const char*)vec.iov_base, (int)vec.iov_len);
        if (n < 0) return (total > 0) ? total : -1;
        total += n;
    }
    return total;
}

uint32_t sys_gettid(void) {
    task_t* current = task_current();
    return current ? current->pid : 0;
}

int sys_madvise(void* addr, uint64_t len, int advice) {
    /* No-op memory advice with POSIX-style argument validation. */
    if (len == 0) return 0;
    if (!addr) return -1;
    uint64_t vaddr = (uint64_t)addr;
    if ((vaddr & 4095ULL) != 0 ||
        vaddr >= 0x0000800000000000ULL ||
        len > 0x0000800000000000ULL - vaddr) {
        return -1;
    }
    switch (advice) {
        case 0:  /* MADV_NORMAL */
        case 1:  /* MADV_RANDOM */
        case 2:  /* MADV_SEQUENTIAL */
        case 3:  /* MADV_WILLNEED */
        case 4:  /* MADV_DONTNEED */
        case 8:  /* MADV_FREE */
        case 9:  /* MADV_REMOVE */
        case 10: /* MADV_DONTFORK */
        case 11: /* MADV_DOFORK */
        case 12: /* MADV_MERGEABLE (accepted as hint) */
        case 14: /* MADV_HUGEPAGE */
        case 15: /* MADV_NOHUGEPAGE */
            return 0;
        default:
            return -1;
    }
}

int sys_sigaltstack(const void* ss, void* oss) {
    if (ss && !is_user_ptr(ss, 24)) return -1;
    if (oss && prepare_user_output(oss, 24) != 0) return -1;
    if (oss) memset(oss, 0, 24); /* report disabled */
    return 0;
}
