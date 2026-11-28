#ifndef _LIBC_H
#define _LIBC_H

#include <stdint.h>
#include <stddef.h>

/* Type definitions */
typedef uint32_t pid_t;

/* Syscall numbers (must match kernel/arch/x86_64/syscall.h) */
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
#define SYS_EXEC_WITH_ARGS 10
#define SYS_FORK    11
#define SYS_WAIT    12
#define SYS_KILL    13
#define SYS_SIGNAL  14
#define SYS_PIPE    15
#define SYS_MMAP    16
#define SYS_MUNMAP  17
#define SYS_SETSID  18
#define SYS_SETPGID 19
#define SYS_GETPGID 20
#define SYS_TCGETPGRP 21
#define SYS_TCSETPGRP 22
#define SYS_MPROTECT 23
#define SYS_DLOPEN  24
#define SYS_DLSYM   25
#define SYS_DLCLOSE 26
#define SYS_CAP_CREATE 27
#define SYS_CAP_GRANT  28
#define SYS_CAP_REVOKE 29
#define SYS_IPC_SEND 30
#define SYS_IPC_RECV 31
#define SYS_IPC_CALL 32
#define SYS_IPC_NOTIFY 33

/* Standard file descriptors */
#define STDIN_FILENO  0
#define STDOUT_FILENO 1
#define STDERR_FILENO 2

/* Syscall inline wrappers */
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

/* Type definitions */
typedef uint32_t pid_t;

#endif
