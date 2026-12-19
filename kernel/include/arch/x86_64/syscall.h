#ifndef _SYSCALL_H
#define _SYSCALL_H

#include <stdint.h>

typedef struct {
    uint64_t r15;
    uint64_t r14;
    uint64_t r13;
    uint64_t r12;
    uint64_t r11;
    uint64_t r10;
    uint64_t r9;
    uint64_t r8;
    uint64_t rbp;
    uint64_t rdi;
    uint64_t rsi;
    uint64_t rdx;
    uint64_t rcx;
    uint64_t rbx;
    uint64_t rax;
} syscall_saved_context_t;

/* System call numbers */
#define SYS_EXIT   0
#define SYS_WRITE  1
#define SYS_READ   2
#define SYS_GETPID 3
#define SYS_YIELD  4
#define SYS_OPEN   5
#define SYS_CLOSE  6
#define SYS_STAT   7
#define SYS_UNLINK 8
#define SYS_EXEC   9
#define SYS_EXEC_WITH_ARGS 10
#define SYS_FORK   11
#define SYS_WAIT   12
#define SYS_KILL   13
#define SYS_SIGNAL 14
#define SYS_PIPE   15
#define SYS_MMAP   16
#define SYS_MUNMAP 17
#define SYS_SETSID 18
#define SYS_SETPGID 19
#define SYS_GETPGID 20
#define SYS_TCGETPGRP 21
#define SYS_TCSETPGRP 22
#define SYS_MPROTECT 23
#define SYS_DLOPEN 24
#define SYS_DLSYM 25
#define SYS_DLCLOSE 26
#define SYS_CAP_CREATE 27
#define SYS_CAP_GRANT 28
#define SYS_CAP_REVOKE 29
#define SYS_IPC_SEND 30
#define SYS_IPC_RECV 31
#define SYS_IPC_CALL 32
#define SYS_IPC_NOTIFY 33

/* musl port syscalls (NovaT native numbers for musl adapter).
 * musl's arch/x86_64/syscall_arch.h replacement maps Linux __NR_*
 * to these numbers so musl binaries run without a Linux-number
 * translation layer. See user_prog/musl/syscall_arch.h. */
#define SYS_BRK 34
#define SYS_ARCH_PRCTL 35
#define SYS_OPENAT 36
#define SYS_LSEEK 37
#define SYS_FSTAT 38
#define SYS_EXIT_GROUP 39
#define SYS_SET_TID_ADDRESS 40
#define SYS_CLOCK_GETTIME 41
#define SYS_NANOSLEEP 42
#define SYS_RT_SIGACTION 43
#define SYS_RT_SIGPROCMASK 44
#define SYS_IOCTL 45
#define SYS_ACCESS 46
#define SYS_DUP 47
#define SYS_DUP2 48
#define SYS_FUTEX 49
#define SYS_UNAME 50
#define SYS_READV 51
#define SYS_WRITEV 52
#define SYS_GETUID 53
#define SYS_GETGID 54
#define SYS_GETEUID 55
#define SYS_GETEGID 56
#define SYS_MADVISE 57
#define SYS_SIGALTSTACK 58
#define SYS_GETTID 59
#define SYS_CLONE 60
#define SYS_SIGRETURN 61
/* NovaT extension: exec with an explicit environment array. */
#define SYS_EXEC_WITH_ARGS_ENV 62
#define SYS_RENAME 63
#define SYS_MKDIR  64
#define SYS_FSYNC  65
/* File-backed shared mappings: flush a range of a MAP_SHARED mapping. */
#define SYS_MSYNC  66
#define SYS_TEST_FREE_FRAMES 67 /* USERMODE_TEST-only leak-test hook */
#define SYS_READDIR 68

/* arch_prctl codes (Linux-compatible for musl TLS) */
#define ARCH_SET_FS 0x1002
#define ARCH_GET_FS 0x1003
#define ARCH_SET_GS 0x1001
#define ARCH_GET_GS 0x1004

/* openat dirfd */
#define AT_FDCWD -100

/* Supported openat flags (append/nonblocking are not implemented). */
#define O_RDONLY 0
#define O_WRONLY 1
#define O_RDWR   2
#define O_CREAT  0x40
#define O_TRUNC  0x200

/* lseek whence */
#ifndef SEEK_SET
#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2
#endif

/* Initialize syscall mechanism */
void syscall_init(void);

/* Syscall handler (called from assembly) */
uint64_t syscall_handler(uint64_t syscall_num, uint64_t arg1, uint64_t arg2, uint64_t arg3, uint64_t arg4, uint64_t arg5, uint64_t arg6,
                         syscall_saved_context_t* saved_context);

/* mmap/munmap flags (POSIX-like) */
#define PROT_NONE   0x0
#define PROT_READ   0x1
#define PROT_WRITE  0x2
#define PROT_EXEC   0x4

#define MAP_SHARED     0x01
#define MAP_PRIVATE    0x02
#define MAP_ANONYMOUS  0x20
#define MAP_FIXED      0x10
#define MAP_GROWSDOWN  0x100   /* region may grow downward on demand faults */
#define MAP_FIXED_NOREPLACE 0x100000  /* fail instead of replacing a mapping */
#define MAP_FAILED     ((void*)-1)

/* Individual syscall implementations */
void sys_exit(int code);
int sys_write(int fd, const char* buf, int count);
int sys_read(int fd, char* buf, int count);
uint32_t sys_getpid(void);
void sys_yield(void);
int sys_open(const char* path);
int sys_close(int fd);
int sys_stat(const char* path, void* user_stat /* vfs_stat_t */);
int sys_unlink(const char* path);
int sys_exec(const char* path);
int sys_exec_with_args(const char* path, int argc, const char** argv);
int sys_exec_with_args_env(const char* path, int argc, const char** argv,
                           int envc, const char** envp);
int sys_fork(const syscall_saved_context_t* saved_context, uint64_t user_rsp);
/* Reaps an exited child and returns its PID; returns 0 when blocked waiting
 * for a child to exit, and -1 when the caller has no children. status_out may
 * be NULL. */
int sys_wait(int* status_out);
int sys_kill(uint32_t pid, int signum);
int sys_signal(int signum, void* handler, void* trampoline);
int sys_pipe(int* fds);
void* sys_mmap(void* addr, uint64_t len, int prot, int flags, int fd, int64_t offset);
int sys_munmap(void* addr, uint64_t len);
int sys_msync(void* addr, uint64_t len, int flags);

/* File-backed shared-mapping bookkeeping (kernel/arch/x86_64/syscall.c).
 * fork retains one reference per inherited alias; address-space teardown
 * releases the ones the task still holds. */
struct task;
void sys_mmap_retain_pages(void* page_table);
void sys_mmap_forget_pages(void* page_table);
void sys_mmap_forget_task(struct task* task);

/* Job control syscalls */
uint32_t sys_setsid(void);
int sys_setpgid(uint32_t pid, uint32_t pgid);
uint32_t sys_getpgid(uint32_t pid);
uint32_t sys_tcgetpgrp(int fd);
int sys_tcsetpgrp(int fd, uint32_t pgid);

/* Dynamic linking syscalls */
int sys_mprotect(void* addr, uint64_t len, int prot);
void* sys_dlopen(const char* filename, int flags);
void* sys_dlsym(void* handle, const char* symbol);
int sys_dlclose(void* handle);

/* musl port syscalls */
void* sys_brk(void* addr);
int sys_arch_prctl(int code, uint64_t addr);
int sys_openat(int dirfd, const char* path, int flags, int mode);
int64_t sys_lseek(int fd, int64_t offset, int whence);
int sys_fstat(int fd, void* user_stat);
void sys_exit_group(int code);
int sys_set_tid_address(int* tidptr);
int sys_clock_gettime(int clk_id, void* user_ts);
int sys_nanosleep(const void* req, void* rem);
int sys_rt_sigaction(int signum, const void* act, void* oldact, uint64_t sigsetsize);
int sys_rt_sigprocmask(int how, const void* set, void* oldset, uint64_t sigsetsize);
int sys_ioctl(int fd, uint64_t request, void* argp);
int sys_access(const char* path, int mode);
int sys_dup(int oldfd);
int sys_dup2(int oldfd, int newfd);
int sys_futex(uint32_t* uaddr, int op, uint32_t val, const void* timeout, uint32_t* uaddr2, uint32_t val3);
int sys_uname(void* user_buf);
int64_t sys_readv(int fd, const void* iov, int iovcnt);
int64_t sys_writev(int fd, const void* iov, int iovcnt);
int sys_madvise(void* addr, uint64_t len, int advice);
int sys_sigaltstack(const void* ss, void* oss);
uint32_t sys_gettid(void);

/* Capability IPC syscalls */
int sys_cap_create(uint32_t obj_type, uint32_t rights);
int sys_cap_grant(int cap_handle, uint32_t rights, int target_pid, int target_slot);
int sys_cap_revoke(int cap_handle);
int sys_ipc_send(int cap_handle, void* msg);
int sys_ipc_recv(int cap_handle, void* msg);
int sys_ipc_call(int cap_handle, void* request, void* reply);
int sys_ipc_notify(int cap_handle, uint32_t badge);

#endif
