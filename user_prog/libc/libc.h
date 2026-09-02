/* relocated userland libc header (moved from kernel/libc.h) */
#ifndef _LIBC_H
#define _LIBC_H

#include <stdint.h>
#include <stddef.h>

/* Type definitions */
typedef uint32_t pid_t;

/* Syscall numbers (must match kernel/syscall.h) */
#define SYS_EXIT    0
#define SYS_WRITE   1
#define SYS_READ    2
#define SYS_GETPID  3
#define SYS_YIELD   4
#define SYS_OPEN    5
#define SYS_CLOSE   6
#define SYS_STAT    7
#define SYS_UNLINK  8
#define SYS_EXEC    9
#define SYS_FORK    10
#define SYS_WAIT    11
#define SYS_KILL    12
#define SYS_SIGNAL  13
#define SYS_PIPE    14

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
        : "a"(num), "S"(arg1)
        : "rcx", "r11", "memory"
    );
    return ret;
}

static inline uint64_t _syscall2(uint64_t num, uint64_t arg1, uint64_t arg2) {
    uint64_t ret;
    __asm__ __volatile__(
        "syscall"
        : "=a"(ret)
        : "a"(num), "S"(arg1), "d"(arg2)
        : "rcx", "r11", "memory"
    );
    return ret;
}

static inline uint64_t _syscall3(uint64_t num, uint64_t arg1, uint64_t arg2, uint64_t arg3) {
    uint64_t ret;
    __asm__ __volatile__(
        "mov %4, %%r10\n\t"
        "syscall"
        : "=a"(ret)
        : "a"(num), "S"(arg1), "d"(arg2), "r"(arg3)
        : "rcx", "r11", "memory", "r10"
    );
    return ret;
}

/* Generic syscall wrapper for test programs */
static inline uint64_t syscall_impl(uint64_t num, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    uint64_t ret;
    __asm__ __volatile__(
        "mov %5, %%r10\n\t"
        "syscall"
        : "=a"(ret)
        : "a"(num), "S"(a1), "d"(a2), "c"(a3), "r"(a4)
        : "rcx", "r11", "memory", "r10", "r8", "r9"
    );
    return ret;
}

/* libc functions */
void exit(int code);
int write(int fd, const void* buf, size_t count);
int read(int fd, void* buf, size_t count);
pid_t getpid(void);
int yield(void);
int open(const char* path);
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
int stat(const char* path, vfs_stat_t* st);
int unlink(const char* path);
int exec(const char* path);
int fork(void);
int wait(int* status_out);
int kill(pid_t pid, int signum);
int signal(int signum, void* handler);
int pipe(int fds[2]);

/* Generic syscall wrapper for test programs */
uint64_t syscall(uint64_t num, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5);

/* Simple string functions */
size_t strlen(const char* s);
char* strcpy(char* dest, const char* src);
void* memcpy(void* dest, const void* src, size_t n);
void* memset(void* s, int c, size_t n);

/* Environment variables */
const char* getenv(const char* name);
int setenv(const char* name, const char* value, int overwrite);
int unsetenv(const char* name);
int putenv(char* string);

/* Additional string functions */
int strcmp(const char* s1, const char* s2);
int strncmp(const char* s1, const char* s2, size_t n);
char* strcat(char* dest, const char* src);
char* strncat(char* dest, const char* src, size_t n);
char* strdup(const char* s);
/* Safe copy that always NUL-terminates. Returns length of src. */
size_t strlcpy(char* dest, const char* src, size_t size);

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
