/* relocated userland libc header (moved from kernel/libc.h) */
#ifndef _LIBC_H
#define _LIBC_H

#include <stdint.h>
#include <stddef.h>

/* Type definitions */
typedef uint32_t pid_t;

/* Syscall numbers (must match kernel/arch/x86_64/syscall.h) */
#define SYS_EXIT       0
#define SYS_WRITE      1
#define SYS_READ       2
#define SYS_GETPID     3
#define SYS_YIELD      4
#define SYS_OPEN       5
#define SYS_CLOSE      6
#define SYS_STAT       7
#define SYS_UNLINK     8
#define SYS_EXEC       9
#define SYS_EXEC_WITH_ARGS 10
#define SYS_FORK       11
#define SYS_WAIT       12
#define SYS_KILL       13
#define SYS_SIGNAL     14
#define SYS_PIPE       15
#define SYS_MMAP       16
#define SYS_MUNMAP     17
#define SYS_SETSID     18
#define SYS_SETPGID    19
#define SYS_GETPGID    20
#define SYS_TCGETPGRP  21
#define SYS_TCSETPGRP  22
#define SYS_MPROTECT   23
#define SYS_DLOPEN     24
#define SYS_DLSYM      25
#define SYS_DLCLOSE    26
#define SYS_CAP_CREATE 27
#define SYS_CAP_GRANT  28
#define SYS_CAP_REVOKE 29
#define SYS_IPC_SEND   30
#define SYS_IPC_RECV   31
#define SYS_IPC_CALL   32
#define SYS_IPC_NOTIFY 33
#define SYS_SIGRETURN  61
#define SYS_EXEC_WITH_ARGS_ENV 62
#define SYS_FSTAT 38
#ifdef NOVAT_USERMODE_TEST
#define SYS_TEST_FREE_FRAMES 67
#endif
#define SYS_OPENAT 36
#define O_RDONLY 0
#define O_WRONLY 1
#define O_RDWR   2
#define O_CREAT  0x40
#define O_TRUNC  0x200
#define AT_FDCWD -100
#define SYS_RENAME 63
#define SYS_MKDIR 64
#define SYS_FSYNC 65
#define SYS_MSYNC 66
#define SYS_READDIR 68
#define SYS_LSEEK 37
#define SYS_IOCTL 45
#define SYS_ACCESS 46
#define SYS_DUP 47
#define SYS_DUP2 48
#define SYS_FUTEX 49
#define SYS_MADVISE 57

typedef int64_t off_t;
#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2

#define F_OK 0
#define X_OK 1
#define W_OK 2
#define R_OK 4

#define MADV_NORMAL     0
#define MADV_RANDOM     1
#define MADV_SEQUENTIAL 2
#define MADV_WILLNEED   3
#define MADV_DONTNEED   4

#define FUTEX_WAIT 0
#define FUTEX_WAKE 1
#define FUTEX_PRIVATE_FLAG 0x80
#define FUTEX_WAIT_PRIVATE (FUTEX_WAIT | FUTEX_PRIVATE_FLAG)
#define FUTEX_WAKE_PRIVATE (FUTEX_WAKE | FUTEX_PRIVATE_FLAG)

#define TIOCGWINSZ 0x5413u
struct winsize {
    uint16_t ws_row;
    uint16_t ws_col;
    uint16_t ws_xpixel;
    uint16_t ws_ypixel;
};
#define PROT_NONE   0x0
#define PROT_READ   0x1
#define PROT_WRITE  0x2
#define PROT_EXEC   0x4

#define MAP_SHARED     0x01
#define MAP_PRIVATE    0x02
#define MAP_ANONYMOUS  0x20
#define MAP_FIXED      0x10
#define MAP_GROWSDOWN  0x100
#define MAP_FAILED     ((void*)-1)

/* Standard file descriptors */
#define STDIN_FILENO  0
#define STDOUT_FILENO 1
#define STDERR_FILENO 2

/* Syscall inline wrappers
 * Convention after syscall_entry fix: rdi=syscall_num, rsi=arg1, rdx=arg2, rcx=arg3(r10), r8=arg4, r9=arg5 */
static inline uint64_t _syscall0(uint64_t num) {
    uint64_t ret;
    __asm__ __volatile__(
        "syscall"
        : "=a"(ret)
        : "a"(num)
        : "rcx", "r11", "memory"
    );
    return ret;
}

static inline uint64_t _syscall1(uint64_t num, uint64_t arg1) {
    uint64_t ret;
    __asm__ __volatile__(
        "syscall"
        : "=a"(ret)
        : "a"(num), "D"(arg1)
        : "rcx", "r11", "memory"
    );
    return ret;
}

static inline uint64_t _syscall2(uint64_t num, uint64_t arg1, uint64_t arg2) {
    uint64_t ret;
    __asm__ __volatile__(
        "syscall"
        : "=a"(ret)
        : "a"(num), "D"(arg1), "S"(arg2)
        : "rcx", "r11", "memory"
    );
    return ret;
}

static inline uint64_t _syscall3(uint64_t num, uint64_t arg1, uint64_t arg2, uint64_t arg3) {
    uint64_t ret;
    __asm__ __volatile__(
        "syscall"
        : "=a"(ret)
        : "a"(num), "D"(arg1), "S"(arg2), "d"(arg3)
        : "rcx", "r11", "memory"
    );
    return ret;
}

static inline uint64_t _syscall4(uint64_t num, uint64_t arg1, uint64_t arg2, uint64_t arg3, uint64_t arg4) {
    uint64_t ret;
    __asm__ __volatile__(
        "mov %5, %%r10\n\t"
        "syscall"
        : "=a"(ret)
        : "a"(num), "D"(arg1), "S"(arg2), "d"(arg3), "r"(arg4)
        : "rcx", "r11", "memory", "r10"
    );
    return ret;
}

static inline uint64_t _syscall5(uint64_t num, uint64_t arg1, uint64_t arg2, uint64_t arg3, uint64_t arg4, uint64_t arg5) {
    uint64_t ret;
    __asm__ __volatile__(
        "mov %5, %%r10\n\t"
        "mov %6, %%r8\n\t"
        "syscall"
        : "=a"(ret)
        : "a"(num), "D"(arg1), "S"(arg2), "d"(arg3), "r"(arg4), "r"(arg5)
        : "rcx", "r11", "memory", "r10", "r8"
    );
    return ret;
}

/* Generic syscall wrapper for test programs */
static inline uint64_t syscall_impl(uint64_t num, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    uint64_t ret;
    __asm__ __volatile__(
        "mov %5, %%r10\n\t"
        "mov %6, %%r8\n\t"
        "syscall"
        : "=a"(ret)
        : "a"(num), "D"(a1), "S"(a2), "d"(a3), "r"(a4), "r"(a5)
        : "rcx", "r11", "memory", "r10", "r8", "r9"
    );
    return ret;
}

/* 6-arg syscall for mmap */
static inline uint64_t _syscall6(uint64_t num, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6) {
    uint64_t ret;
    __asm__ __volatile__(
        "mov %5, %%r10\n\t"
        "mov %6, %%r8\n\t"
        "mov %7, %%r9\n\t"
        "syscall"
        : "=a"(ret)
        : "a"(num), "D"(a1), "S"(a2), "d"(a3), "r"(a4), "r"(a5), "r"(a6)
        : "rcx", "r11", "memory", "r10", "r8", "r9"
    );
    return ret;
}

/* libc functions */
__attribute__((noreturn)) void exit(int code);
int write(int fd, const void* buf, size_t count);
int read(int fd, void* buf, size_t count);
pid_t getpid(void);
int yield(void);
int open(const char* path);
int openat(int dirfd, const char* path, int flags, int mode);
int close(int fd);
typedef struct {
    uint64_t inode;
    uint32_t mode;
    uint32_t uid;
    uint32_t gid;
    uint64_t size;
    uint64_t atime;
    uint64_t mtime;
    uint64_t ctime;
    uint32_t nlink;
} vfs_stat_t;
typedef struct {
    uint64_t inode;
    uint32_t type;
    char name[256];
} vfs_dirent_t;
int readdir(const char* path, vfs_dirent_t* entries, size_t capacity);
int stat(const char* path, vfs_stat_t* st);
int fstat(int fd, vfs_stat_t* st);
off_t lseek(int fd, off_t offset, int whence);
int ioctl(int fd, uint64_t request, void* arg);
int access(const char* path, int mode);
int dup(int oldfd);
int dup2(int oldfd, int newfd);
int futex(uint32_t* uaddr, int op, uint32_t val, const void* timeout,
          uint32_t* uaddr2, uint32_t val3);
#ifdef NOVAT_USERMODE_TEST
uint32_t test_free_frames(void);
#endif
int unlink(const char* path);
int rename(const char* oldpath, const char* newpath);
int mkdir(const char* path, int mode);
int fsync(int fd);
int exec(const char* path);
int exec_with_args(const char* path, int argc, const char** argv);
int exec_with_env(const char* path, int argc, const char** argv, int envc, const char** envp);
int fork(void);
int wait(int* status_out);
int kill(pid_t pid, int signum);
int signal(int signum, void* handler);
int pipe(int fds[2]);

/* Memory mapping */
void* mmap(void* addr, size_t len, int prot, int flags, int fd, off_t offset);
int munmap(void* addr, size_t len);
int msync(void* addr, size_t len, int flags);
int madvise(void* addr, size_t len, int advice);
#define MS_ASYNC 1
#define MS_SYNC  4

/* Dynamic linking */
void* dlopen(const char* filename, int flags);
void* dlsym(void* handle, const char* symbol);
int dlclose(void* handle);

/* Memory protection */
int mprotect(void* addr, size_t len, int prot);

/* Job control */
pid_t setsid(void);
int setpgid(pid_t pid, pid_t pgid);
pid_t getpgid(pid_t pid);
pid_t tcgetpgrp(int fd);
int tcsetpgrp(int fd, pid_t pgid);

/* Capability IPC */
#define CAP_OBJ_ENDPOINT 1
#define CAP_OBJ_MEMORY   2
#define CAP_OBJ_INTERRUPT 3
#define CAP_OBJ_PORT     4
#define CAP_OBJ_DEVICE   5
#define CAP_OBJ_THREAD   6
#define CAP_OBJ_PROCESS  7

#define CAP_RIGHT_READ    (1 << 0)
#define CAP_RIGHT_WRITE   (1 << 1)
#define CAP_RIGHT_CALL    (1 << 2)
#define CAP_RIGHT_GRANT   (1 << 3)
#define CAP_RIGHT_REVOKE  (1 << 4)
#define CAP_RIGHT_MANAGE  (1 << 5)
#define CAP_RIGHT_ALL     (CAP_RIGHT_READ | CAP_RIGHT_WRITE | CAP_RIGHT_CALL | \
                           CAP_RIGHT_GRANT | CAP_RIGHT_REVOKE | CAP_RIGHT_MANAGE)

#define IPC_MAX_DATA 120

typedef struct {
    uint32_t type;
    uint32_t flags;
    uint64_t sender;
    uint64_t data[IPC_MAX_DATA / 8];
    uint64_t caps[2];
    uint32_t cap_count;
    uint32_t data_len;
} ipc_message_t;

#define IPC_MSG_NORMAL   0
#define IPC_MSG_CALL     1
#define IPC_MSG_REPLY    2
#define IPC_MSG_NOTIFY   3
#define IPC_MSG_CAP_XFER 4

#define IPC_FLAG_BLOCKING   (1 << 0)
#define IPC_FLAG_NONBLOCK   (1 << 1)
#define IPC_FLAG_REPLY      (1 << 2)

int cap_create(uint32_t obj_type, uint32_t rights);
int cap_grant(int cap_handle, uint32_t rights, int target_pid, int target_slot);
int cap_revoke(int cap_handle);
int ipc_send(int cap_handle, ipc_message_t* msg);
int ipc_recv(int cap_handle, ipc_message_t* msg);
int ipc_call(int cap_handle, ipc_message_t* request, ipc_message_t* reply);
int ipc_notify(int cap_handle, uint32_t badge);

/* Generic syscall wrapper for test programs */
uint64_t syscall(uint64_t num, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5);

/* Simple string functions */
size_t strlen(const char* s);
char* strcpy(char* dest, const char* src);
void* memcpy(void* dest, const void* src, size_t n);
void* memset(void* s, int c, size_t n);
int memcmp(const void* a, const void* b, size_t n);

/* Environment variables */
const char* getenv(const char* name);
int setenv(const char* name, const char* value, int overwrite);
int unsetenv(const char* name);
void __libc_init_env(char** envp);
int putenv(char* string);

/* Additional string functions */
int strcmp(const char* s1, const char* s2);
int strncmp(const char* s1, const char* s2, size_t n);
char* strcat(char* dest, const char* src);
char* strncat(char* dest, const char* src, size_t n);
char* strdup(const char* s);
char* strchr(const char* s, int c);

/* Safe copy that always NUL-terminates. Returns length of src. */
size_t strlcpy(char* dest, const char* src, size_t size);

/* Integer conversion */
int atoi(const char* s);
void ltoa(long n, char* s, size_t size);

/* Memory allocation */
void* malloc(size_t size);
void* calloc(size_t nmemb, size_t size);
void* realloc(void* ptr, size_t size);
void free(void* ptr);

/* Printf-style output */
int printf(const char* fmt, ...);
int sprintf(char* buf, const char* fmt, ...);
int snprintf(char* buf, size_t size, const char* fmt, ...);

/* Utility functions */
int abs(int x);
int min(int a, int b);
int max(int a, int b);

#endif
