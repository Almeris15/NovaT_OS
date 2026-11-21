/*
 * kernel/lib/libc.c - Kernel-side libc shim
 *
 * This file provides the minimal libc subset needed by the kernel itself.
 * It is NOT the user-space libc; that lives in user_prog/libc/libc.c.
 *
 * Kernel-side responsibilities:
 *   - Syscall wrappers (stat, unlink, exec, fork, wait, kill, signal, pipe)
   - Environment variables (getenv, setenv, unsetenv, putenv)
   - Low-level I/O (write -> serial port)
 *
 * String functions (strlen, strcpy, strcmp, memcpy, memset, etc.) are
 * provided by kernel/lib/string.c.
 * Memory allocation (malloc, free, realloc, calloc) is provided by
 * kernel/mm/heap.c.
 * Formatted output (printf, snprintf, etc.) is provided by kernel/lib/debug.c.
 *
 * User programs must NOT include or link against this file. They should
 * use user_prog/libc/libc.c instead.
 */

#include <lib/libc.h>
#include <drivers/serial.h>

_Static_assert(sizeof(pid_t) == 4, "pid_t must be 32-bit");
_Static_assert(STDOUT_FILENO == 1, "STDOUT_FILENO must be 1");

/* Syscall wrappers - kernel-side */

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

int wait(int* status_out) {
    return (int)_syscall1(SYS_WAIT, (uint64_t)status_out);
}

int kill(pid_t pid, int signum) {
    return (int)_syscall2(SYS_KILL, (uint64_t)pid, (uint64_t)signum);
}

int signal(int signum, void* handler) {
    return (int)_syscall2(SYS_SIGNAL, (uint64_t)signum, (uint64_t)handler);
}

int pipe(int fds[2]) {
    return (int)_syscall1(SYS_PIPE, (uint64_t)fds);
}

/* ============ Environment Variables ============ */

#define MAX_ENV_VARS 64
typedef struct { char* name; char* value; } env_kv_t;
static env_kv_t __env[MAX_ENV_VARS];

static int __env_find(const char* name) {
    for (int i = 0; i < MAX_ENV_VARS; i++) {
        if (__env[i].name && strcmp(__env[i].name, name) == 0) return i;
    }
    return -1;
}

const char* getenv(const char* name) {
    if (!name || !*name) return NULL;
    int idx = __env_find(name);
    return (idx >= 0) ? __env[idx].value : NULL;
}

int setenv(const char* name, const char* value, int overwrite) {
    if (!name || !*name || !value) return -1;
    int idx = __env_find(name);
    if (idx >= 0) {
        if (!overwrite) return 0;
        size_t nlen = strlen(name) + 1;
        size_t vlen = strlen(value) + 1;
        char* ndup = (char*)malloc(nlen);
        char* vdup = (char*)malloc(vlen);
        if (!ndup || !vdup) { if (ndup) free(ndup); return -1; }
        memcpy(ndup, name, nlen);
        memcpy(vdup, value, vlen);
        if (__env[idx].name) free(__env[idx].name);
        if (__env[idx].value) free(__env[idx].value);
        __env[idx].name = ndup;
        __env[idx].value = vdup;
        return 0;
    }
    /* Insert new */
    for (int i = 0; i < MAX_ENV_VARS; i++) {
        if (!__env[i].name) {
            size_t nlen = strlen(name) + 1;
            size_t vlen = strlen(value) + 1;
            char* ndup = (char*)malloc(nlen);
            char* vdup = (char*)malloc(vlen);
            if (!ndup || !vdup) { if (ndup) free(ndup); return -1; }
            memcpy(ndup, name, nlen);
            memcpy(vdup, value, vlen);
            __env[i].name = ndup;
            __env[i].value = vdup;
            return 0;
        }
    }
    return -1; /* No space */
}

int unsetenv(const char* name) {
    if (!name || !*name) return -1;
    int idx = __env_find(name);
    if (idx < 0) return 0;
    if (__env[idx].name) { free(__env[idx].name); __env[idx].name = NULL; }
    if (__env[idx].value) { free(__env[idx].value); __env[idx].value = NULL; }
    return 0;
}

int putenv(char* string) {
    if (!string) return -1;
    /* Format: NAME=VALUE */
    char* eq = NULL;
    for (char* p = string; *p; p++) { if (*p == '=') { eq = p; break; } }
    if (!eq) return -1;
    *eq = '\0';
    int rc = setenv(string, eq + 1, 1);
    *eq = '=';
    return rc;
}

/* ============ Low-level I/O ============ */

int write(int fd, const void* buf, size_t count) {
    (void)fd;
    if (!buf || count == 0) return 0;
    const char* p = (const char*)buf;
    for (size_t i = 0; i < count; i++) {
        serial_putc(p[i]);
    }
    return (int)count;
}
