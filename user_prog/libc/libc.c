/*
 * user_prog/libc/libc.c - User-space libc
 *
 * This file provides the full libc for user programs running in NovaT_OS.
 * It is NOT the kernel-side libc; that lives in kernel/lib/libc.c.
 *
 * User-space responsibilities:
 *   - Complete syscall wrappers (all 34 syscalls)
   - String functions (strlen, strcpy, strcmp, memcpy, memset, etc.)
   - Memory allocation (malloc, free, realloc, calloc)
   - Formatted output (printf, snprintf, sprintf, vprintf)
   - Environment variables (getenv, setenv, unsetenv, putenv)
   - Integer conversion (atoi, ltoa)
   - Utility functions (abs, min, max)
   - Dynamic linking stubs (dlopen, dlsym, dlclose)
   - Memory mapping (mmap, munmap)
   - Memory protection (mprotect)
   - Capability IPC (cap_create, cap_grant, cap_revoke, ipc_*)
   - Job control (setsid, setpgid, getpgid, tcgetpgrp, tcsetpgrp)
 *
 * The kernel-side libc (kernel/lib/libc.c) is a minimal shim that provides
 * only what the kernel needs internally: syscall wrappers, environment
 * variables, and low-level serial I/O. User programs must use this file,
 * not kernel/lib/libc.c.
 *
 * Syscall ABI (x86-64 System V convention):
 *   rax = syscall number
 *   rdi = arg1, rsi = arg2, rdx = arg3, r10 = arg4, r8 = arg5, r9 = arg6
 *   Return value in rax, error if negative.
 */

#include "libc.h"

_Static_assert(sizeof(pid_t) == 4, "pid_t must be 32-bit");
_Static_assert(sizeof(off_t) == 8, "off_t must be 64-bit");
_Static_assert(STDOUT_FILENO == 1, "STDOUT_FILENO must be 1");
_Static_assert(IPC_MAX_DATA == 120, "IPC_MAX_DATA must be 120");

/* Generic syscall wrapper */
uint64_t syscall(uint64_t num, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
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

/* Exit the current process */
__attribute__((noreturn)) void exit(int code) {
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
    return openat(AT_FDCWD, path, O_RDONLY, 0);
}

/* All standalone static programs enter through one ABI adapter.  Without an
 * explicit entry point ld may use the first helper function in a source file,
 * which appeared to work for single-function examples but crashed programs
 * such as the editor before main was reached. */
extern int main(int argc, char** argv, char** envp);
__attribute__((weak, noreturn)) void _start(int argc, char** argv, char** envp) {
    exit(main(argc, argv, envp));
}

int openat(int dirfd, const char* path, int flags, int mode) {
    return (int)_syscall4(SYS_OPENAT, (uint64_t)dirfd, (uint64_t)path,
                          (uint64_t)flags, (uint64_t)mode);
}

int close(int fd) {
    return (int)_syscall1(SYS_CLOSE, (uint64_t)fd);
}

int stat(const char* path, vfs_stat_t* st) {
    return (int)_syscall2(SYS_STAT, (uint64_t)path, (uint64_t)st);
}

int readdir(const char* path, vfs_dirent_t* entries, size_t capacity) {
    return (int)_syscall3(SYS_READDIR, (uint64_t)path, (uint64_t)entries,
                          (uint64_t)capacity);
}

int fstat(int fd, vfs_stat_t* st) {
    return (int)_syscall2(SYS_FSTAT, (uint64_t)fd, (uint64_t)st);
}

off_t lseek(int fd, off_t offset, int whence) {
    return (off_t)(int64_t)_syscall3(SYS_LSEEK, (uint64_t)fd, (uint64_t)offset,
                                     (uint64_t)whence);
}

int ioctl(int fd, uint64_t request, void* arg) {
    return (int)_syscall3(SYS_IOCTL, (uint64_t)fd, request, (uint64_t)arg);
}

int access(const char* path, int mode) {
    return (int)_syscall2(SYS_ACCESS, (uint64_t)path, (uint64_t)mode);
}

int dup(int oldfd) {
    return (int)_syscall1(SYS_DUP, (uint64_t)oldfd);
}

int dup2(int oldfd, int newfd) {
    return (int)_syscall2(SYS_DUP2, (uint64_t)oldfd, (uint64_t)newfd);
}

int futex(uint32_t* uaddr, int op, uint32_t val, const void* timeout,
          uint32_t* uaddr2, uint32_t val3) {
    return (int)_syscall6(SYS_FUTEX, (uint64_t)uaddr, (uint64_t)op,
                          (uint64_t)val, (uint64_t)timeout,
                          (uint64_t)uaddr2, (uint64_t)val3);
}

#ifdef NOVAT_USERMODE_TEST
uint32_t test_free_frames(void) {
    return (uint32_t)_syscall0(SYS_TEST_FREE_FRAMES);
}
#endif

int unlink(const char* path) {
    return (int)_syscall1(SYS_UNLINK, (uint64_t)path);
}

int rename(const char* oldpath, const char* newpath) {
    return (int)_syscall2(SYS_RENAME, (uint64_t)oldpath, (uint64_t)newpath);
}

int mkdir(const char* path, int mode) {
    return (int)_syscall2(SYS_MKDIR, (uint64_t)path, (uint64_t)mode);
}

int fsync(int fd) {
    return (int)_syscall1(SYS_FSYNC, (uint64_t)fd);
}

int exec(const char* path) {
    return (int)_syscall1(SYS_EXEC, (uint64_t)path);
}

int exec_with_args(const char* path, int argc, const char** argv) {
    return (int)_syscall3(SYS_EXEC_WITH_ARGS, (uint64_t)path, (uint64_t)argc, (uint64_t)argv);
}

int exec_with_env(const char* path, int argc, const char** argv, int envc, const char** envp) {
    return (int)_syscall5(SYS_EXEC_WITH_ARGS_ENV, (uint64_t)path, (uint64_t)argc,
                          (uint64_t)argv, (uint64_t)envc, (uint64_t)envp);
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

static __attribute__((naked, noreturn)) void signal_return_trampoline(void) {
    __asm__ __volatile__(
        "mov $61, %rax\n\t"
        "syscall\n\t"
        "ud2\n\t");
}

int signal(int signum, void* handler) {
    return (int)_syscall3(SYS_SIGNAL, (uint64_t)signum, (uint64_t)handler,
                          (uint64_t)signal_return_trampoline);
}

int pipe(int fds[2]) {
    return (int)_syscall1(SYS_PIPE, (uint64_t)fds);
}

void* mmap(void* addr, size_t len, int prot, int flags, int fd, off_t offset) {
    return (void*)_syscall6(SYS_MMAP, (uint64_t)addr, (uint64_t)len, (uint64_t)prot, (uint64_t)flags, (uint64_t)fd, (uint64_t)offset);
}

int munmap(void* addr, size_t len) {
    return (int)_syscall2(SYS_MUNMAP, (uint64_t)addr, (uint64_t)len);
}

int msync(void* addr, size_t len, int flags) {
    return (int)_syscall3(SYS_MSYNC, (uint64_t)addr, (uint64_t)len,
                          (uint64_t)flags);
}

int madvise(void* addr, size_t len, int advice) {
    return (int)_syscall3(SYS_MADVISE, (uint64_t)addr, (uint64_t)len,
                          (uint64_t)advice);
}

/* ============ Dynamic Linking ============ */

void* dlopen(const char* filename, int flags) {
    return (void*)_syscall2(SYS_DLOPEN, (uint64_t)filename, (uint64_t)flags);
}

void* dlsym(void* handle, const char* symbol) {
    return (void*)_syscall2(SYS_DLSYM, (uint64_t)handle, (uint64_t)symbol);
}

int dlclose(void* handle) {
    return (int)_syscall1(SYS_DLCLOSE, (uint64_t)handle);
}

/* Memory protection */
int mprotect(void* addr, size_t len, int prot) {
    return (int)_syscall3(SYS_MPROTECT, (uint64_t)addr, (uint64_t)len, (uint64_t)prot);
}

/* ============ Job Control ============ */

pid_t setsid(void) {
    return (pid_t)_syscall0(SYS_SETSID);
}

int setpgid(pid_t pid, pid_t pgid) {
    return (int)_syscall2(SYS_SETPGID, (uint64_t)pid, (uint64_t)pgid);
}

pid_t getpgid(pid_t pid) {
    return (pid_t)_syscall1(SYS_GETPGID, (uint64_t)pid);
}

pid_t tcgetpgrp(int fd) {
    return (pid_t)_syscall1(SYS_TCGETPGRP, (uint64_t)fd);
}

int tcsetpgrp(int fd, pid_t pgid) {
    return (int)_syscall2(SYS_TCSETPGRP, (uint64_t)fd, (uint64_t)pgid);
}

/* ============ Capability IPC ============ */

int cap_create(uint32_t obj_type, uint32_t rights) {
    return (int)_syscall2(SYS_CAP_CREATE, (uint64_t)obj_type, (uint64_t)rights);
}

int cap_grant(int cap_handle, uint32_t rights, int target_pid, int target_slot) {
    return (int)_syscall4(SYS_CAP_GRANT, (uint64_t)cap_handle, (uint64_t)rights, 
                          (uint64_t)target_pid, (uint64_t)target_slot);
}

int cap_revoke(int cap_handle) {
    return (int)_syscall1(SYS_CAP_REVOKE, (uint64_t)cap_handle);
}

int ipc_send(int cap_handle, ipc_message_t* msg) {
    return (int)_syscall2(SYS_IPC_SEND, (uint64_t)cap_handle, (uint64_t)msg);
}

int ipc_recv(int cap_handle, ipc_message_t* msg) {
    return (int)_syscall2(SYS_IPC_RECV, (uint64_t)cap_handle, (uint64_t)msg);
}

int ipc_call(int cap_handle, ipc_message_t* request, ipc_message_t* reply) {
    return (int)_syscall3(SYS_IPC_CALL, (uint64_t)cap_handle, (uint64_t)request, (uint64_t)reply);
}

int ipc_notify(int cap_handle, uint32_t badge) {
    return (int)_syscall2(SYS_IPC_NOTIFY, (uint64_t)cap_handle, (uint64_t)badge);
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
        /* Replace existing */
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

/* Initialize the user-space environment table from the envp array supplied on
 * the initial process stack. Programs call this before using getenv(). */
void __libc_init_env(char** envp) {
    for (int i = 0; envp && envp[i]; i++) {
        const char* entry = envp[i];
        char name[128];
        size_t n = 0;
        while (entry[n] && entry[n] != '=' && n + 1 < sizeof(name)) {
            name[n] = entry[n];
            n++;
        }
        if (entry[n] != '=') continue;
        name[n] = '\0';
        setenv(name, entry + n + 1, 1);
    }
}

/* ============ String Functions ============ */

size_t strlen(const char* s) {
    size_t len = 0;
    while (s && s[len]) len++;
    return len;
}

char* strcpy(char* dest, const char* src) {
    char* orig = dest;
    while (*src) {
        *dest++ = *src++;
    }
    *dest = '\0';
    return orig;
}

int strcmp(const char* s1, const char* s2) {
    while (*s1 && *s2 && *s1 == *s2) {
        s1++;
        s2++;
    }
    return (unsigned char)*s1 - (unsigned char)*s2;
}

int strncmp(const char* s1, const char* s2, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (!s1[i] || !s2[i] || s1[i] != s2[i])
            return (unsigned char)s1[i] - (unsigned char)s2[i];
    }
    return 0;
}

char* strcat(char* dest, const char* src) {
    while (*dest) dest++;
    while (*src) {
        *dest++ = *src++;
    }
    *dest = '\0';
    return dest;
}

char* strncat(char* dest, const char* src, size_t n) {
    while (*dest) dest++;
    for (size_t i = 0; i < n && src[i]; i++) {
        *dest++ = src[i];
    }
    *dest = '\0';
    return dest;
}

char* strchr(const char* s, int c) {
    while (*s) {
        if (*s == (char)c) return (char*)s;
        s++;
    }
    return NULL;
}

char* strdup(const char* s) {
    size_t len = strlen(s) + 1;
    char* dup = (char*)malloc(len);
    if (dup) memcpy(dup, s, len);
    return dup;
}

/* Safe copy that always NUL-terminates. Returns length of src. */
size_t strlcpy(char* dest, const char* src, size_t size) {
    size_t src_len = 0;
    while (src[src_len]) src_len++;
    if (size == 0) return src_len;
    size_t copy_len = (src_len >= size) ? (size - 1) : src_len;
    for (size_t i = 0; i < copy_len; i++) dest[i] = src[i];
    dest[copy_len] = '\0';
    return src_len;
}

int atoi(const char* s) {
    int n = 0, neg = 0;
    while (*s == ' ') s++;
    if (*s == '-') { neg = 1; s++; }
    while (*s >= '0' && *s <= '9') { n = n * 10 + (*s - '0'); s++; }
    return neg ? -n : n;
}

void ltoa(long n, char* s, size_t size) {
    if (n == 0) {
        strlcpy(s, "0", size);
        return;
    }
    int neg = (n < 0);
    if (neg) n = -n;
    char buf[32], *p = buf + sizeof(buf);
    *--p = '\0';
    while (n > 0) {
        *--p = '0' + (n % 10);
        n /= 10;
    }
    if (neg) *--p = '-';
    strlcpy(s, p, size);
}

void* memcpy(void* dest, const void* src, size_t n) {
    uint8_t* d = (uint8_t*)dest;
    const uint8_t* s = (const uint8_t*)src;
    for (size_t i = 0; i < n; i++) {
        d[i] = s[i];
    }
    return dest;
}

void* memset(void* s, int c, size_t n) {
    uint8_t* p = (uint8_t*)s;
    for (size_t i = 0; i < n; i++) {
        p[i] = (uint8_t)c;
    }
    return s;
}

int memcmp(const void* a, const void* b, size_t n) {
    const uint8_t* pa = (const uint8_t*)a;
    const uint8_t* pb = (const uint8_t*)b;
    for (size_t i = 0; i < n; i++) {
        if (pa[i] != pb[i]) return (int)pa[i] - (int)pb[i];
    }
    return 0;
}

/* ============ Memory Allocation ============ */

/* Heap allocator backed by the small static arena plus anonymous mmap
 * regions. The editor can hold up to an 8 MiB text buffer, so the old fixed
 * 64 KiB arena is only the initial region; later regions are mapped in
 * geometric steps and tracked in the same address-ordered block list. Only
 * physically adjacent blocks are coalesced, and each region stays a separate
 * mmap (so at most a handful of VMA-table slots are consumed). */
#define HEAP_SIZE (64 * 1024)
#define HEAP_GROW_INITIAL (256 * 1024)
#define HEAP_GROW_MAX (4 * 1024 * 1024)
#define ALLOC_MAGIC 0xDEADBEEF

typedef struct alloc_header {
    uint32_t magic;
    size_t size;
    int is_free;
    struct alloc_header* next;
} alloc_header_t;

static uint8_t __heap[HEAP_SIZE] __attribute__((aligned(16)));
static alloc_header_t* __heap_free_list = NULL;
static size_t __heap_next_grow = HEAP_GROW_INITIAL;

static void __heap_insert_ordered(alloc_header_t* block) {
    if (!__heap_free_list ||
        (uintptr_t)block < (uintptr_t)__heap_free_list) {
        block->next = __heap_free_list;
        __heap_free_list = block;
        return;
    }
    alloc_header_t* prev = __heap_free_list;
    while (prev->next && (uintptr_t)prev->next < (uintptr_t)block) {
        prev = prev->next;
    }
    block->next = prev->next;
    prev->next = block;
}

static void __heap_init(void) {
    if (__heap_free_list) return;  /* Already initialized */
    alloc_header_t* hdr = (alloc_header_t*)__heap;
    hdr->magic = ALLOC_MAGIC;
    hdr->size = HEAP_SIZE - sizeof(alloc_header_t);
    hdr->is_free = 1;
    hdr->next = NULL;
    __heap_free_list = hdr;
}

static int __heap_grow(size_t min_payload) {
    size_t size = __heap_next_grow;
    if (size < min_payload + sizeof(alloc_header_t)) {
        size = min_payload + sizeof(alloc_header_t);
    }
    size = (size + 4095u) & ~(size_t)4095u;
    void* region = mmap(NULL, size, PROT_READ | PROT_WRITE,
                        MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (region == MAP_FAILED) return -1;
    alloc_header_t* hdr = (alloc_header_t*)region;
    hdr->magic = ALLOC_MAGIC;
    hdr->size = size - sizeof(alloc_header_t);
    hdr->is_free = 1;
    hdr->next = NULL;
    __heap_insert_ordered(hdr);
    if (__heap_next_grow < HEAP_GROW_MAX) {
        __heap_next_grow *= 2;
        if (__heap_next_grow > HEAP_GROW_MAX) __heap_next_grow = HEAP_GROW_MAX;
    }
    return 0;
}

void* malloc(size_t size) {
    if (size == 0) return NULL;
    if (!__heap_free_list) __heap_init();

    alloc_header_t* best = NULL;
    for (int attempt = 0; attempt < 2; attempt++) {
        alloc_header_t* curr = __heap_free_list;
        /* Find best-fit free block */
        while (curr) {
            if (curr->is_free && curr->size >= size) {
                if (!best || curr->size < best->size) {
                    best = curr;
                }
            }
            curr = curr->next;
        }
        if (best) break;
        if (__heap_grow(size) != 0) return NULL;
    }
    if (!best) return NULL;  /* Out of memory */

    /* Split block if large enough */
    if (best->size > size + sizeof(alloc_header_t) + 16) {
        alloc_header_t* new_hdr = (alloc_header_t*)((uint8_t*)best + sizeof(alloc_header_t) + size);
        new_hdr->magic = ALLOC_MAGIC;
        new_hdr->size = best->size - size - sizeof(alloc_header_t);
        new_hdr->is_free = 1;
        new_hdr->next = best->next;
        best->next = new_hdr;
        best->size = size;
    }

    best->is_free = 0;
    return (void*)((uint8_t*)best + sizeof(alloc_header_t));
}

void free(void* ptr) {
    if (!ptr) return;
    alloc_header_t* hdr = (alloc_header_t*)((uint8_t*)ptr - sizeof(alloc_header_t));
    if (hdr->magic != ALLOC_MAGIC) return;  /* Invalid pointer */
    hdr->is_free = 1;

    /* Coalesce physically adjacent free blocks. The list is address-ordered;
     * blocks from separate mmap regions are never adjacent, so they stay
     * distinct. */
    alloc_header_t* curr = __heap_free_list;
    while (curr && curr->next) {
        uint8_t* curr_end = (uint8_t*)curr + sizeof(alloc_header_t) + curr->size;
        if (curr->is_free && curr->next->is_free &&
            curr_end == (uint8_t*)curr->next) {
            curr->size += sizeof(alloc_header_t) + curr->next->size;
            curr->next = curr->next->next;
        } else {
            curr = curr->next;
        }
    }
}

void* calloc(size_t nmemb, size_t size) {
    size_t total = nmemb * size;
    void* ptr = malloc(total);
    if (ptr) {
        memset(ptr, 0, total);
    }
    return ptr;
}

void* realloc(void* ptr, size_t size) {
    if (!ptr) return malloc(size);
    if (size == 0) { free(ptr); return NULL; }

    alloc_header_t* hdr = (alloc_header_t*)((uint8_t*)ptr - sizeof(alloc_header_t));
    if (hdr->magic != ALLOC_MAGIC) return NULL;

    if (hdr->size >= size) return ptr;  /* Block is large enough */

    void* new_ptr = malloc(size);
    if (!new_ptr) return NULL;
    memcpy(new_ptr, ptr, hdr->size);
    free(ptr);
    return new_ptr;
}

/* ============ Printf Implementation ============ */

static int __vsnprintf(char* buf, size_t size, const char* fmt, __builtin_va_list args) {
    size_t written = 0;
    const char* p = fmt;

    while (*p && written < size - 1) {
        if (*p != '%') {
            buf[written++] = *p++;
            continue;
        }

        p++;  /* Skip '%' */
        if (!*p) break;

        /* Support length prefix 'l' for 64-bit values (e.g. %lu, %ld, %lx) */
        if (*p == 'l' && *(p + 1)) {
            p++;
            switch (*p) {
            case 'd': {
                long val = __builtin_va_arg(args, long);
                char nbuf[32];
                int nlen = 0;
                if (val < 0) {
                    buf[written++] = '-';
                    val = -val;
                }
                if (val == 0) {
                    nbuf[nlen++] = '0';
                } else {
                    long tmp = val;
                    while (tmp > 0) {
                        nbuf[nlen++] = '0' + (tmp % 10);
                        tmp /= 10;
                    }
                }
                for (int i = nlen - 1; i >= 0 && written < size - 1; i--) {
                    buf[written++] = nbuf[i];
                }
                break;
            }
            case 'u': {
                unsigned long val = __builtin_va_arg(args, unsigned long);
                char nbuf[32];
                int nlen = 0;
                if (val == 0) {
                    nbuf[nlen++] = '0';
                } else {
                    unsigned long tmp = val;
                    while (tmp > 0) {
                        nbuf[nlen++] = '0' + (tmp % 10);
                        tmp /= 10;
                    }
                }
                for (int i = nlen - 1; i >= 0 && written < size - 1; i--) {
                    buf[written++] = nbuf[i];
                }
                break;
            }
            case 'x': {
                unsigned long val = __builtin_va_arg(args, unsigned long);
                const char* hex = "0123456789abcdef";
                char nbuf[32];
                int nlen = 0;
                if (val == 0) {
                    nbuf[nlen++] = '0';
                } else {
                    unsigned long tmp = val;
                    while (tmp > 0) {
                        nbuf[nlen++] = hex[tmp & 0xF];
                        tmp >>= 4;
                    }
                }
                for (int i = nlen - 1; i >= 0 && written < size - 1; i--) {
                    buf[written++] = nbuf[i];
                }
                break;
            }
            default:
                buf[written++] = *p;
                break;
            }
            p++;
            continue;
        }

        switch (*p) {
        case 'd': {
            int val = __builtin_va_arg(args, int);
            char nbuf[32];
            int nlen = 0;
            if (val < 0) {
                buf[written++] = '-';
                val = -val;
            }
            if (val == 0) {
                nbuf[nlen++] = '0';
            } else {
                int tmp = val;
                while (tmp > 0) {
                    nbuf[nlen++] = '0' + (tmp % 10);
                    tmp /= 10;
                }
            }
            for (int i = nlen - 1; i >= 0 && written < size - 1; i--) {
                buf[written++] = nbuf[i];
            }
            break;
        }
        case 's': {
            const char* str = __builtin_va_arg(args, const char*);
            while (*str && written < size - 1) {
                buf[written++] = *str++;
            }
            break;
        }
        case 'c': {
            int val = __builtin_va_arg(args, int);
            buf[written++] = (char)val;
            break;
        }
        case 'x': {
            unsigned int val = __builtin_va_arg(args, unsigned int);
            const char* hex = "0123456789abcdef";
            char nbuf[16];
            int nlen = 0;
            if (val == 0) {
                nbuf[nlen++] = '0';
            } else {
                while (val > 0) {
                    nbuf[nlen++] = hex[val & 0xF];
                    val >>= 4;
                }
            }
            for (int i = nlen - 1; i >= 0 && written < size - 1; i--) {
                buf[written++] = nbuf[i];
            }
            break;
        }
        case 'u': {
            unsigned int val = __builtin_va_arg(args, unsigned int);
            char nbuf[16];
            int nlen = 0;
            if (val == 0) {
                nbuf[nlen++] = '0';
            } else {
                unsigned int tmp = val;
                while (tmp > 0) {
                    nbuf[nlen++] = '0' + (tmp % 10);
                    tmp /= 10;
                }
            }
            for (int i = nlen - 1; i >= 0 && written < size - 1; i--) {
                buf[written++] = nbuf[i];
            }
            break;
        }
        case '%':
            buf[written++] = '%';
            break;
        default:
            buf[written++] = *p;
            break;
        }
        p++;
    }

    if (written < size) {
        buf[written] = '\0';
    }
    return (int)written;
}

int snprintf(char* buf, size_t size, const char* fmt, ...) {
    __builtin_va_list args;
    __builtin_va_start(args, fmt);
    int ret = __vsnprintf(buf, size, fmt, args);
    __builtin_va_end(args);
    return ret;
}

int sprintf(char* buf, const char* fmt, ...) {
    __builtin_va_list args;
    __builtin_va_start(args, fmt);
    int ret = __vsnprintf(buf, 4096, fmt, args);
    __builtin_va_end(args);
    return ret;
}

int printf(const char* fmt, ...) {
    __builtin_va_list args;
    __builtin_va_start(args, fmt);
    char buf[1024];
    int ret = __vsnprintf(buf, sizeof(buf), fmt, args);
    __builtin_va_end(args);
    write(STDOUT_FILENO, buf, ret);
    return ret;
}

/* ============ Utility Functions ============ */

int abs(int x) {
    return x < 0 ? -x : x;
}

int min(int a, int b) {
    return a < b ? a : b;
}

int max(int a, int b) {
    return a > b ? a : b;
}
