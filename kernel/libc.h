#ifndef _LIBC_H
#define _LIBC_H

#include <stdint.h>
#include <stddef.h>

/* Syscall numbers (must match kernel/syscall.h) */
#define SYS_EXIT    0
#define SYS_WRITE   1
#define SYS_READ    2
#define SYS_GETPID  3
#define SYS_YIELD   4

/* Standard file descriptors */
#define STDIN_FILENO  0
#define STDOUT_FILENO 1
#define STDERR_FILENO 2

/* Syscall inline wrappers */
static inline void _syscall0(uint64_t num) {
    __asm__ __volatile__(
        "syscall"
        :
        : "a"(num)
        : "rcx", "r11", "memory"
    );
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

/* libc functions */
void exit(int code);
int write(int fd, const void* buf, size_t count);
int read(int fd, void* buf, size_t count);
pid_t getpid(void);
int yield(void);

/* Simple string functions */
size_t strlen(const char* s);
char* strcpy(char* dest, const char* src);
void* memcpy(void* dest, const void* src, size_t n);
void* memset(void* s, int c, size_t n);

/* Type definitions */
typedef uint32_t pid_t;

#endif
