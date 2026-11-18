# NovaT_OS User-Mode Programming Guide

**Last Updated:** September 4, 2026

---

## Overview

NovaT_OS supports **64-bit user-mode (Ring 3)** execution with:

- **33+ system calls** via `SYSCALL/SYSRET` fast path (see `kernel/arch/x86_64/syscall.h`)
- **Static linking** only (no dynamic loader yet)
- **Demand paging** with stack auto-growth (up to 8MB)
- **Signal framework** (20+ signals) delivered via `scheduler_tick()` and syscall return
- **IPC**: Pipes, message queues, capability-based IPC
- **Environment variables**: `getenv`/`setenv`/`unsetenv` shell builtins
- **Filesystem access**: Btrfs (read-only) + MemFS (writable `/mem`) — see [ARCHITECTURE.md §7](../ARCHITECTURE.md#7-filesystem-architecture)

---

## 1. User Program Structure

### Entry Point

```c
// User programs start at 0x400000
// x86-64 System V ABI:
//   rdi = argc
//   rsi = argv (pointer to array of string pointers)
//   rdx = envp (environment, currently unused)
int main(int argc, char** argv) {
    // Your code here
    return 0;
}
```

### Minimal Example (`user_prog/hello.c`)

```c
#include "libc.h"

int main(int argc, char** argv) {
    printf("Hello, NovaT_OS!\n");
    printf("argc = %d\n", argc);
    for (int i = 0; i < argc; i++) {
        printf("argv[%d] = %s\n", i, argv[i]);
    }
    return 0;
}
```

### Build

```bash
cd user_prog
make hello        # Creates build/hello.bin
cd ..
make run          # Run in QEMU
# In shell: exec /hello arg1 arg2
```

---

## 2. System Call Reference

### Syscall Numbers (`user_prog/libc/libc.h`)

```c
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
// ... more in kernel/arch/x86_64/syscall.h
```

### Process Management

#### `exit(int code)`

```c
void exit(int code);  // Never returns
```

Terminates current process. Parent receives exit code via `wait()`.

#### `fork(void)`

```c
int fork(void);  // Returns child PID in parent, 0 in child
```

Creates child process with **copy-on-write** memory. Child gets identical memory state, separate PID.

#### `exec(const char* path)`

```c
int exec(const char* path);  // Never returns on success
```

Loads and executes ELF64 binary at `path`. Replaces current process image.

- Arguments/environment passed via `exec_with_args()` internally
- On failure: returns -1

#### `wait(int* status_out)`

```c
int wait(int* status_out);  // Returns child PID, or 0 if blocked
```

Waits for any child to exit. Stores exit status in `*status_out`.

#### `getpid(void)`

```c
pid_t getpid(void);  // Returns current process ID
```

#### `yield(void)`

```c
int yield(void);  // Returns 0
```

Voluntarily yields CPU to scheduler.

---

### File I/O

#### `open(const char* path)`

```c
int open(const char* path);  // Returns fd >= 0, or -1
```

Opens file for reading. Supports:

- Btrfs files (read-only)
- MemFS files under `/mem/` (read/write)
- Device files under `/dev/`

#### `close(int fd)`

```c
int close(int fd);
```

#### `read(int fd, void* buf, size_t count)`

```c
int read(int fd, void* buf, size_t count);  // Returns bytes read
```

#### `write(int fd, const void* buf, size_t count)`

```c
int write(int fd, const void* buf, size_t count);  // Returns bytes written
```

- `fd=1`: stdout (console)
- `fd=2`: stderr (console)
- Other fds: VFS (files, pipes, devices)

#### `stat(const char* path, vfs_stat_t* st)`

```c
int stat(const char* path, vfs_stat_t* st);
```

Fills `vfs_stat_t`:

```c
typedef struct {
    uint64_t inode;
    uint32_t mode;      // File type + permissions
    uint32_t uid, gid;
    uint64_t size;      // File size in bytes
    uint64_t atime, mtime, ctime;
    uint32_t nlink;     // Link count
} vfs_stat_t;
```

#### `unlink(const char* path)`

```c
int unlink(const char* path);  // Remove file
```

Only works on `/mem/` (MemFS) in current implementation.

---

### Signals

#### `signal(int signum, void* handler)`

```c
int signal(int signum, void (*handler)(int));
```

Registers signal handler. `handler` can be:

- Function pointer: custom handler
- `NULL` / `SIG_DFL` (0): default action
- `SIG_IGN` (1): ignore signal

Custom handlers run in ring 3 and return through the user-space signal trampoline,
which restores the interrupted register and stack state. Pending handlers are
currently delivered at syscall return boundaries.

#### `kill(pid_t pid, int signum)`

```c
int kill(pid_t pid, int signum);  // Send signal to process
```

#### Signal Numbers (`kernel/signal.h`)

```c
#define SIGHUP    1   // Hangup
#define SIGINT    2   // Ctrl+C
#define SIGQUIT   3   // Ctrl+\
#define SIGILL    4   // Illegal instruction
#define SIGTRAP   5   // Trace trap
#define SIGABRT   6   // abort()
#define SIGBUS    7   // Bus error
#define SIGFPE    8   // Floating point exception
#define SIGKILL   9   // Cannot be caught/ignored
#define SIGUSR1   10  // User-defined 1
#define SIGSEGV   11  // Segmentation fault
#define SIGUSR2   12  // User-defined 2
#define SIGPIPE   13  // Broken pipe
#define SIGALRM   14  // Alarm
#define SIGTERM   15  // Termination
#define SIGCHLD   17  // Child exited
#define SIGCONT   18  // Continue
#define SIGSTOP   19  // Cannot be caught/ignored
#define SIGTSTP   20  // Ctrl+Z
```

#### Default Actions

| Signal | Default Action |
| -------- | ---------------- |
| SIGTERM, SIGINT, SIGQUIT, SIGSEGV, SIGBUS, SIGILL, SIGFPE | Exit (code 128+signum) |
| SIGKILL, SIGSTOP | Cannot be caught/ignored |
| Others | Ignore |

#### Signal Handler

```c
void handler(int signum) {
    // Called on user stack
    // Async-signal-safe functions only
    // Return resumes interrupted code
}
```

---

### Pipes (IPC)

#### `pipe(int fds[2])`

```c
int pipe(int fds[2]);  // fds[0]=read end, fds[1]=write end
```

Creates a unidirectional pipe with a 4KB ring buffer.

#### Usage Pattern

```c
int fds[2];
pipe(fds);
if (fork() == 0) {
    // Child: write
    write(fds[1], "hello", 5);
    exit(0);
} else {
    // Parent: wait for the child, then read the buffered data
    int status;
    wait(&status);
    char buf[100];
    read(fds[0], buf, sizeof(buf));
    close(fds[0]);
    close(fds[1]);
}
```

The current pipe implementation returns immediately when the buffer is empty
and does not yet maintain per-process endpoint references across `fork()`.

---

### Environment Variables

#### `getenv(const char* name)`

```c
const char* getenv(const char* name);  // Returns value or NULL
```

#### `setenv(const char* name, const char* value, int overwrite)`

```c
int setenv(const char* name, const char* value, int overwrite);
```

#### `unsetenv(const char* name)`

```c
int unsetenv(const char* name);
```

#### `putenv(char* string)`  // "NAME=VALUE"

```c
int putenv(char* string);
```

---

## 3. User-Space Libc (`user_prog/libc/`)

### String Functions

```c
size_t strlen(const char* s);
char* strcpy(char* dest, const char* src);
char* strcat(char* dest, const char* src);
int strcmp(const char* s1, const char* s2);
int strncmp(const char* s1, const char* s2, size_t n);
char* strdup(const char* s);
size_t strlcpy(char* dest, const char* src, size_t size);
void* memcpy(void* dest, const void* src, size_t n);
void* memset(void* s, int c, size_t n);
```

### Memory Allocation

```c
void* malloc(size_t size);      // 64KB heap per process
void* calloc(size_t nmemb, size_t size);
void* realloc(void* ptr, size_t size);
void free(void* ptr);
```

- First-fit allocator with coalescing
- Per-process heap (not shared)

### Formatted Output

```c
int printf(const char* fmt, ...);
int sprintf(char* buf, const char* fmt, ...);
int snprintf(char* buf, size_t size, const char* fmt, ...);
```

**Format specifiers**: `%d`, `%u`, `%x`, `%s`, `%c`, `%ld`, `%lu`, `%lx`, `%%`

---

## 4. ELF Binary Format

### Requirements

- **64-bit ELF** (`ELFCLASS64`)
- **Executable type** (`ET_EXEC`)
- **x86-64 machine** (`EM_X86_64`)
- **Entry point** at `0x400000`
- **Static linking** (no `.interp`, no dynamic section)

### Program Headers

| Type | Purpose |
| ---- | ------- |
| `PT_LOAD` | Loadable segment (code/data) |
| `PT_GNU_STACK` | Stack permissions (RW, no execute) |

### Loader Behavior (`kernel/elf.c`)

1. Validates ELF header
2. Iterates `PT_LOAD` segments
3. Maps each segment into user page tables
4. Zero-fills BSS (mem_size > file_size)
5. Sets up user stack (demand-paged at `0x7FFFFFFFFFFF`)
6. Sets `argc`/`argv` in registers per ABI
7. Jumps to entry point via `iretq`

---

## 5. Shell Commands

### Built-in Commands (18)

| Command | Description |
| --------- | ------------- |
| `help` | Show command list |
| `clear` | Clear screen |
| `mem` | Show free memory frames |
| `ps` | List all tasks |
| `top` | Show tasks + memory |
| `date` | Show system uptime |
| `ls [path]` | List directory |
| `cd <path>` | Change directory |
| `pwd` | Print working directory |
| `mkdir <path>` | Create directory (under `/mem/`) |
| `cat <path>` | Print file contents |
| `touch <path>` | Create empty file (under `/mem/`) |
| `rm <path>` | Remove file |
| `echo [text] [> or >>] <path>` | Print or write to file |
| `exec <path>` | Execute user program |
| `kill <pid> [sig]` | Send signal (default SIGTERM) |
| `testpipe` | Test pipe functionality |
| `testdev` | Test /dev/ device files |

### Running Programs

```bash
> exec /hello arg1 arg2
> exec /test_signals
> exec /test_fork
> exec /test_pipes
> exec /test_args_env hello world
> exec /calc 2 + 3
> exec /fileutil copy /mem/a /mem/b
> exec /editor
```

---

## 6. Example Programs

### Signal Test (`user_prog/test_signals.c`)

```c
#include "libc.h"

void handler(int sig) {
    printf("Caught signal %d\n", sig);
}

int main() {
    signal(SIGUSR1, handler);
    printf("PID: %d, waiting for SIGUSR1...\n", getpid());
    for (;;) yield();
}
```

### Fork Test (`user_prog/test_fork.c`)

```c
#include "libc.h"

int main() {
    int pid = fork();
    if (pid == 0) {
        printf("Child: PID=%d, Parent=%d\n", getpid(), getppid());
        exit(42);
    } else {
        int status;
        wait(&status);
        printf("Parent: child exited with %d\n", status);
    }
    return 0;
}
```

### Pipe Test (`user_prog/test_pipes.c`)

```c
#include "libc.h"

int main() {
    int fds[2];
    pipe(fds);
    if (fork() == 0) {
        close(fds[0]);
        write(fds[1], "Hello from child!", 17);
        close(fds[1]);
        exit(0);
    }
    close(fds[1]);
    char buf[100];
    read(fds[0], buf, sizeof(buf));
    printf("Parent received: %s\n", buf);
    close(fds[0]);
    wait(NULL);
    return 0;
}
```

---

## 7. Debugging User Programs

### Printf Debugging

```c
printf("Debug: value = %d\n", value);
```

### Shell Inspection

```bash
> ps              # List all processes
> top             # Tasks + memory
> kill <pid>      # Send SIGTERM
> kill <pid> 9    # Send SIGKILL
```

### Serial Output (QEMU)

```bash
make run-serial
# Output in build/log/serial.log
```

---

## 8. Limitations

| Feature | Status |
| --------- | -------- |
| Dynamic linking | ❌ Not implemented |
| Threads / pthreads | ❌ Not implemented |
| `mmap` / `munmap` | ❌ Not implemented |
| `select` / `poll` | ❌ Not implemented |
| Networking | ❌ Not implemented |
| Large file support (>4GB) | ❌ Limited by 32-bit size in some places |
| Resource limits (`setrlimit`) | ❌ Not implemented |

---

## 9. Adding New User Programs

1. Create `user_prog/myprog.c`
2. Add to `PROGRAMS` list in `user_prog/Makefile`:

   ```makefile
   PROGRAMS = hello fibonacci ... myprog
   ```

3. Add build rule:

   ```makefile
   myprog: mkdirs myprog.c libc/libc.c
    $(CC) $(CFLAGS) -o $(BUILD_DIR)/myprog.o myprog.c
    $(CC) $(CFLAGS) -o $(BUILD_DIR)/libc_myprog.o libc/libc.c
    $(LD) $(LDFLAGS) -o $(BUILD_DIR)/myprog $(BUILD_DIR)/myprog.o $(BUILD_DIR)/libc_myprog.o
    $(OBJCOPY) -O binary $(BUILD_DIR)/myprog $(BUILD_DIR)/myprog.bin
    @echo "Built: myprog"
   ```

4. Build: `cd user_prog && make && cd ..`
5. Run: `exec /myprog`

---

## 10. Quick Reference Card

### Syscall Wrappers (from libc.h)

```c
exit(code)           write(fd, buf, n)     read(fd, buf, n)
getpid()             yield()               open(path)
close(fd)            stat(path, &st)       unlink(path)
exec(path)           fork()                wait(&status)
kill(pid, sig)       signal(sig, handler)  pipe(fds)
getenv(name)         setenv(name, val, 1)  unsetenv(name)
```

### Standard FDs

```c
#define STDIN_FILENO  0
#define STDOUT_FILENO 1
#define STDERR_FILENO 2
```

### Device Files

```bash
/dev/null    - Discards writes, EOF on read
/dev/zero    - Infinite zeros on read
/dev/random  - Entropy-based random (blocking)
/dev/urandom - Non-blocking PRNG
/dev/tty0-3  - Virtual terminals
/dev/fb      - Framebuffer (stub)
```

---

## 11. Revision History

| Date | Changes |
| ------ | --------- |
| 2026-09-04 | Updated syscall count (33+), signal delivery description, added ARCHITECTURE.md cross-references |
| 2026-09-02 | Initial user-mode programming guide |
| 2026-11-09 | Typo and markdown warning change |
