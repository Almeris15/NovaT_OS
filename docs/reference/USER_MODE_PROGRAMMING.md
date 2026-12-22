# NovaT_OS User-Mode Programming Guide

**Last Updated:** November 30, 2026

---

## Overview

NovaT_OS supports **64-bit user-mode (Ring 3)** execution with:

- **60+ system calls** via the `SYSCALL` entry path (`IRETQ` return), see [SYSCALL_ABI.md](SYSCALL_ABI.md)
- **Static linking** only (no dynamic loader yet)
- **Demand paging** with stack auto-growth (up to 8MB)
- **Signal framework** (20+ signals) delivered via `scheduler_tick()` and syscall return
- **IPC**: Pipes, message queues, capability-based IPC
- **Environment variables**: `getenv`/`setenv`/`unsetenv` shell builtins
- **Filesystem access**: VFS file I/O, MemFS, and the VM-only writable Btrfs volume at `/persist` — see [ARCHITECTURE.md §7](../ARCHITECTURE.md#7-filesystem-architecture)

---

## Syscall ABI

The authoritative description is [SYSCALL_ABI.md](SYSCALL_ABI.md). In brief:

| Register | Purpose |
| --- | --- |
| `RAX` | System-call number on entry; return value on return |
| `RDI` | Argument 1 |
| `RSI` | Argument 2 |
| `RDX` | Argument 3 |
| `R10` | Argument 4 |
| `R8` | Argument 5 |
| `R9` | Argument 6 |

`SYSCALL` clobbers `RCX` and `R11`; every other general-purpose register except
`RAX` is preserved across the call. The kernel returns through `IRETQ`, which
re-enables interrupts. Syscalls return `0` or a positive value on success and
`-1` on failure unless the syscall documents otherwise (`mmap` uses
`MAP_FAILED`). Pointer arguments are validated against the caller's page table
before use, and `argv`/`envp` arrays are capped at 64 entries.

For static ELF programs, `RDI`, `RSI`, and `RDX` are initialized as `argc`,
`argv`, and `envp` at the process entry point, and the Linux-style argument
block (`argc`, `argv`, `envp`, `auxv`) is placed on the initial user stack.
`exec <path> [args...]` forwards the shell's arguments and environment
(`PATH=/bin`, `HOME=/`, `USER=root` by default) through
`SYS_EXEC_WITH_ARGS_ENV`.

---

## 1. User Program Structure

### Entry Point

```c
// User programs start at 0x400000
// x86-64 System V ABI:
//   rdi = argc
//   rsi = argv (pointer to array of string pointers)
//   rdx = envp (environment pointer; call __libc_init_env(envp) for getenv)
int main(int argc, char** argv, char** envp) {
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
make hello        # Builds build/hello
cd ..
make              # Rebuilds the image and its embedded /bin archive
make run          # Run in QEMU
# In shell: exec /bin/hello arg1 arg2
```

`make -C user_prog` builds static ELF files in `user_prog/build/`; it does not
install them in a guest image. The root build packages a curated subset under
`/bin` because the BIOS loader stages the kernel in the 512 KiB window below
`0xA0000`. For a test image with the editor and file utility, use:

```bash
make vm-userland-test
```

That gate builds a profile packaging `/bin/editor`, `/bin/fileutil`, and
`/bin/persist_init`, then boots with a disposable writable disk at `/persist`.
The editor accepts `n <text>`, `s <path>`, and `q`; for example, at the guest
shell type:

```text
exec /bin/editor
n hello from novat
s /persist/notes.txt
q
```

The G16 gate verifies editor save, file copy, directory listing, move/remove,
cold-boot persistence, and injected device I/O failures. `exec` returns to the
shell when the user program exits, so several programs can be launched in one
session:

```text
exec /bin/fileutil ls /persist
exec /bin/fileutil copy /persist/notes.txt /persist/backup.txt
```

Dynamic linking is not required for this workflow.

### Packaging an arbitrary static program

Any static program built against `user_prog/libc` can be placed in `/bin` for a
source build. Three steps:

1. Write `user_prog/mytool.c` with the usual `libc.h` entry point:

   ```c
   #include "libc.h"

   int main(int argc, char** argv) {
       printf("mytool: %d argument(s)\n", argc);
       if (argc > 1) printf("first: %s\n", argv[1]);
       return 0;
   }
   ```

2. Add the name to the archive build with `PACKAGED_USER_PROGS_EXTRA`; the
   root Makefile forwards it to `user_prog/Makefile` as `EXTRA_PROGRAMS`:

   ```bash
   # UEFI image: the normal /bin set plus /bin/mytool
   make PACKAGED_USER_PROGS_EXTRA="mytool" uefi-image

   # BIOS image: the default set already nearly fills the 512 KiB staging
   # window, so start from a smaller base set.
   make PACKAGED_USER_PROGS="u0test" PACKAGED_USER_PROGS_EXTRA="mytool"
   ```

3. Boot and run it:

   ```text
   exec /bin/mytool alpha beta
   ```

   To keep a profile's own `/bin` set (for example the U2 editor/fileutil
   profile) and add the program, set both variables; the extra list is appended
   to whatever base list is selected:

   ```bash
   make U2_TEST=1 VM_STORAGE=1 VM_STORAGE_TEST=1 \
        PACKAGED_USER_PROGS="persist_init editor fileutil" \
        PACKAGED_USER_PROGS_EXTRA="mytool"
   ```

   To build and inspect one program without producing an image:

   ```bash
   make -C user_prog EXTRA_PROGRAMS=mytool mytool
   # user_prog/build/mytool
   ```

The archive stores whole ELF images in the kernel image, so every extra or
larger program consumes BIOS staging space; the BIOS image fails to build or
boot once the 512 KiB limit is exceeded. The UEFI image has a larger budget but
still embeds the same archive. Release bundles produced by `make vm-release-test`
ship the image (with its packaged `/bin`), not the toolchain, so programs added
this way must be packaged before the bundle is created. General on-guest package
installation (copying an external binary into a running system) is not
implemented.

---

## 2. System Call Reference

### Syscall Numbers

`kernel/include/arch/x86_64/syscall.h` is the source of truth. The first
group is:

```c
#define SYS_EXIT                  0
#define SYS_WRITE                 1
#define SYS_READ                  2
#define SYS_GETPID                3
#define SYS_YIELD                 4
#define SYS_OPEN                  5
#define SYS_CLOSE                 6
#define SYS_STAT                  7
#define SYS_UNLINK                8
#define SYS_EXEC                  9
#define SYS_EXEC_WITH_ARGS        10
#define SYS_FORK                  11
#define SYS_WAIT                  12
#define SYS_KILL                  13
#define SYS_SIGNAL                14
#define SYS_PIPE                  15
#define SYS_MMAP                  16
#define SYS_MUNMAP                17
/* ... plus process groups, mprotect, IPC, musl numbers, and ... */
#define SYS_EXEC_WITH_ARGS_ENV    62   /* NovaT extension: explicit envp */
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
int exec(const char* path);  // 0 on success, -1 on failure
```

Loads and executes ELF64 binary at `path`. Replaces current process image.

- `exec_with_args(path, argc, argv)` keeps an explicit argument vector.
- `exec_with_env(path, argc, argv, envc, envp)` (`SYS_EXEC_WITH_ARGS_ENV`) also
  passes an environment. The shell uses it so the new image receives `argc`,
  `argv`, and `envp`.
- On failure: returns -1 and the caller keeps its address space, ring, and
  context, so the shell can report the error and keep running; on success the
  replaced caller does not resume.

#### `wait(int* status_out)`

```c
int wait(int* status_out);  // Returns child PID, or 0 if blocked
```

Waits for any child to exit. Stores exit status in `*status_out` when non-NULL.
Returns the child PID after reaping; returns `0` when it blocks waiting for a
child to exit, and `-1` if there are no children. A NULL status pointer is
supported.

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

The shell keeps a small environment (`PATH=/bin`, `HOME=/`, `USER=root` by
default) and forwards it to a new image through
`SYS_EXEC_WITH_ARGS_ENV`. Programs call `__libc_init_env(envp)` from `_start`
before using `getenv`.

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
void* malloc(size_t size);      // 64 KiB static arena plus growable mmap regions
void* calloc(size_t nmemb, size_t size);
void* realloc(void* ptr, size_t size);
void free(void* ptr);
```

- Best-fit allocator with free-block splitting and physically adjacent coalescing
- Per-process heap (not shared); grows in anonymous mmap regions up to 4 MiB per
  region so the editor can hold its 8 MiB text buffer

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
5. Sets up the user stack (top `0x7FFFFFF000`, demand-paged on touch) and the
   initial argument block at `0x7FFF0000`
6. Sets `RDI`/`RSI`/`RDX` to `argc`/`argv`/`envp` per ABI
7. Jumps to entry point via `iretq`

---

## 5. Shell Commands

### Built-in Commands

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
| `exec <path> [args...]` | Execute user program from `/bin` or `/mem` |
| `env` / `setenv` / `unsetenv` | List, set, or remove shell environment entries |
| `kill <pid> [sig]` | Send signal (default SIGTERM) |
| `testpipe` | Test pipe functionality |
| `testdev` | Test /dev/ device files |

### Running Programs

```bash
> exec /bin/hello arg1 arg2
> exec /bin/u0test alpha beta
> exec /bin/test_mmap
```

Bare names resolve through the shell's `PATH` (default `/bin`). Only the
packaged subset is available under `/bin`; programs written to `/mem` can also
be launched by path.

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
| `mmap` / `munmap` | ✅ Anonymous mappings via the six-argument ABI; file-backed `MAP_SHARED` and `MAP_PRIVATE` with a fixed 32-region VMA table, grow-down mappings, and partial `munmap`/`mprotect` split/merge |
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
5. To install it in the boot image, add the program name to
   `PACKAGED_USER_PROGS` in the root `Makefile`, then rebuild; otherwise it is
   only available under `user_prog/build/`.
6. Run: `exec /bin/myprog` (or `exec myprog` with `PATH=/bin`).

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
| 2026-11-30 | Added the formal syscall ABI link, packaged `/bin` launch subset, `exec` argv/env, and corrected syscall numbers |
| 2026-09-04 | Updated syscall count (33+), signal delivery description, added ARCHITECTURE.md cross-references |
| 2026-09-02 | Initial user-mode programming guide |
| 2026-11-09 | Typo and markdown warning change |
