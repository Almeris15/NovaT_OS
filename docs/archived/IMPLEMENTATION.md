# Implementation Details

## Features Implemented

### Signal Framework

- Signal registration via SYS_SIGNAL syscall (37)
- Signal delivery via SYS_KILL syscall (41)
- 20+ signal types (SIGTERM, SIGKILL, SIGUSR1, SIGUSR2, etc.)
- Signal handlers with context preservation

**Files:** kernel/syscall.c, kernel/task.c, kernel/task.h

### Pipe and IPC

- Pipe creation via SYS_PIPE syscall (33)
- 4KB ring buffer for each pipe
- Inter-process communication between parent and child
- Bidirectional data transfer

**Files:** kernel/syscall.c, kernel/block.c, kernel/task.c

### Device Files

- `/dev/null` - Discard all writes
- `/dev/zero` - Read unlimited zeros
- `/dev/random` - Generate random bytes
- `/dev/ttyN` - Virtual terminals

**Files:** kernel/fs/vfs.c

### Copy-on-Write Fork

- Efficient fork() using CoW mechanism
- Page-level copy tracking
- Automatic page duplication on write
- Memory optimization for process creation

**Files:** kernel/paging.c, kernel/task.c, kernel/vmm.c

### Environment Variables

- getenv() - Retrieve environment variable
- setenv() - Set environment variable
- SYS_GETENV (42) and SYS_SETENV (43) syscalls
- Process-level environment storage

**Files:** kernel/syscall.c, kernel/task.c, kernel/libc.c

### Shell Enhancements

- `top` command - Show running tasks and memory
- `date` command - Show system uptime
- 18 total shell commands available

**Files:** kernel/shell.c

---

## User Test Programs

All programs are 64-bit ELF binaries, statically linked with kernel libc.

### test_signals

Tests signal handling framework

- Signal registration
- Signal delivery
- Process termination with signals

**Run:** `exec /test_signals`

### test_pipes

Tests pipe and IPC functionality

- Pipe creation
- Data transfer
- Inter-process communication

**Run:** `exec /test_pipes`

### test_fork

Tests fork and copy-on-write

- Process creation
- Memory independence
- Parent-child relationships

**Run:** `exec /test_fork`

### test_args_env

Tests argc/argv and environment variables

- Argument parsing
- Environment variable access
- Custom environment variables

**Run:** `exec /test_args_env arg1 arg2 arg3`

### test_files

Tests file I/O and device files

- File open/close/read/write
- Device file access
- Directory operations

**Run:** `exec /test_files`

---

## Shell Commands (18 Total)

| Command | Purpose | Example |
|---------|---------|---------|
| help | Show command list | `help` |
| clear | Clear screen | `clear` |
| mem | Show free memory frames | `mem` |
| ps | List running processes | `ps` |
| top | Show processes and memory | `top` |
| date | Show system uptime | `date` |
| ls | List directory | `ls /` |
| cd | Change directory | `cd /mem` |
| pwd | Print working directory | `pwd` |
| mkdir | Create directory | `mkdir /mem/test` |
| cat | Print file contents | `cat /mem/file.txt` |
| touch | Create empty file | `touch /mem/file.txt` |
| rm | Remove file | `rm /mem/file.txt` |
| echo | Print or write text | `echo hello > /mem/file.txt` |
| exec | Execute user program | `exec /test_signals` |
| kill | Send signal to process | `kill 5 15` |
| testpipe | Test pipe functionality | `testpipe` |
| testdev | Test device files | `testdev` |

---

## Syscalls Implemented

| Syscall | Number | Purpose |
|---------|--------|---------|
| SYS_SIGNAL | 37 | Register signal handler |
| SYS_KILL | 41 | Send signal to process |
| SYS_PIPE | 33 | Create pipe |
| SYS_GETENV | 42 | Get environment variable |
| SYS_SETENV | 43 | Set environment variable |

---

## Building and Running

### Build Kernel

```bash
cd c:\Users\Arthur\Documents\GitHub\NovaT_OS
make clean
make
```

### Build User Programs

```bash
cd user_programs
make clean
make
```

### Run

```bash
make run
```

---

## Testing

### Verify Shell Commands

```bash
> help
> top
> date
> ps
```

### Test All Features

```bash
> exec /test_signals    # Signal handling
> exec /test_pipes      # Pipe IPC
> exec /test_fork       # Process creation
> exec /test_args_env hello world   # Arguments
> exec /test_files      # File I/O
```

---

## Architecture

**Kernel:**

- 64-bit protected mode with paging
- GDT, IDT, TSS for privilege levels
- Preemptive scheduler with time-slice preemption
- Memory management with demand paging
- File system: BTRFS tree traversal

**User Mode:**

- Ring 3 privilege level
- Syscall interface (51 syscalls total)
- ELF64 program loading
- Static libc linking

**IPC & Signals:**

- Signal framework for inter-process communication
- Pipes for data transfer between processes
- Device files for I/O abstraction

---

## Key Files

**Kernel:**

- kernel/kernel.c - Main kernel entry
- kernel/shell.c - Interactive shell (18 commands)
- kernel/task.c - Process management
- kernel/paging.c - Memory management
- kernel/syscall.c - Syscall implementations

**User Programs:**

- user_programs/test_signals.c
- user_programs/test_pipes.c
- user_programs/test_fork.c
- user_programs/test_args_env.c
- user_programs/test_files.c

**File System:**

- kernel/fs/vfs.c - Virtual file system
- kernel/fs/btrfs.c - BTRFS implementation

---

## Status

✓ Phase 2 features complete
✓ 5 test programs created
✓ 18 shell commands
✓ 50+ syscalls
✓ Full documentation
