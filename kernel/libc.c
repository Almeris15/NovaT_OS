#include "libc.h"

/* Exit the current process */
void exit(int code) {
    _syscall1(SYS_EXIT, (uint64_t)code);
    /* Should not return */
    for (;;) {
        __asm__ __volatile__("hlt");
    }
}

/* Write to a file descriptor */
int write(int fd, const void* buf, size_t count) {
    return (int)_syscall3(SYS_WRITE, (uint64_t)fd, (uint64_t)buf, (uint64_t)count);
}

/* Read from a file descriptor */
int read(int fd, void* buf, size_t count) {
    return (int)_syscall3(SYS_READ, (uint64_t)fd, (uint64_t)buf, (uint64_t)count);
}

/* Get current process ID */
pid_t getpid(void) {
    return (pid_t)_syscall0(SYS_GETPID);
}

/* Yield CPU to another task */
int yield(void) {
    _syscall0(SYS_YIELD);
    return 0;
}

int open(const char* path) {
    return (int)_syscall1(SYS_OPEN, (uint64_t)path);
}

int close(int fd) {
    return (int)_syscall1(SYS_CLOSE, (uint64_t)fd);
}

int stat(const char* path, vfs_stat_t* st) {
    return (int)_syscall2(SYS_STAT, (uint64_t)path, (uint64_t)st);
}

int unlink(const char* path) {
    return (int)_syscall1(SYS_UNLINK, (uint64_t)path);
}

int exec(const char* path) {
    return (int)_syscall1(SYS_EXEC, (uint64_t)path);
}

int fork(void) {
    return (int)_syscall0(SYS_FORK);
}

/* strlen - return length of string */
size_t strlen(const char* s) {
    size_t n = 0;
    while (s[n]) {
        n++;
    }
    return n;
}

/* strcpy - copy string */
char* strcpy(char* dest, const char* src) {
    char* d = dest;
    while ((*d++ = *src++) != '\0');
    return dest;
}

/* memcpy - copy memory */
void* memcpy(void* dest, const void* src, size_t n) {
    unsigned char* d = (unsigned char*)dest;
    const unsigned char* s = (const unsigned char*)src;
    for (size_t i = 0; i < n; i++) {
        d[i] = s[i];
    }
    return dest;
}

/* memset - set memory */
void* memset(void* s, int c, size_t n) {
    unsigned char* p = (unsigned char*)s;
    for (size_t i = 0; i < n; i++) {
        p[i] = (unsigned char)c;
    }
    return s;
}
