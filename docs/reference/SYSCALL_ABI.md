# Syscall ABI

This document is the formal description of the NovaT_OS user/kernel boundary.
`kernel/include/arch/x86_64/syscall.h` is the source of truth for syscall
numbers and flags; this document defines the calling convention, register
preservation and error rules that programs may rely on.

## Entry and return

User code enters the kernel with the `SYSCALL` instruction. The kernel returns
through an `IRETQ` frame, which also re-enables interrupts (`IF=1`) on return.

- `SYSCALL` itself clobbers `RCX` (return `RIP`) and `R11` (saved `RFLAGS`) as
  required by the x86-64 architecture. Those two registers are therefore not
  preserved across a system call.
- The kernel restores every other general-purpose register (`RBX`, `RBP`,
  `R12`–`R15`) from the value the user program had before the call.
- `RAX` is the only register whose value is replaced: it carries the syscall
  number on entry and the result on return.
- The user stack pointer is restored exactly, and the return path forces
  interrupts on. A syscall is not a preemption point for user-visible state
  other than `RAX`, `RCX` and `R11`.
- Kernel-internal task switches and signal delivery save a larger context than
  this ABI; programs must not assume that scheduler state is visible in
  registers.

## Arguments

| Register | Meaning |
| --- | --- |
| `RAX` | Syscall number (entry) / result (return) |
| `RDI` | Argument 1 |
| `RSI` | Argument 2 |
| `RDX` | Argument 3 |
| `R10` | Argument 4 |
| `R8` | Argument 5 |
| `R9` | Argument 6 |

This is the standard x86-64 `SYSCALL` convention, not the `libc` function-call
convention (`RCX` is never an argument register at the syscall boundary).

## Results and errors

Unless a syscall documents otherwise:

- `0` or a positive value means success.
- `-1` (all bits set in the returned `RAX`) means failure.
- `SYS_MMAP` returns the mapping address and `MAP_FAILED` (`(void *)-1`) on
  failure; a successful mapping is always page aligned and non-zero.
- `SYS_EXEC`, `SYS_EXEC_WITH_ARGS` and `SYS_EXEC_WITH_ARGS_ENV` return `0` once
  the new image has been loaded and staged for the calling task. A user-mode
  caller does not regain control of the replaced image; the kernel returns
  directly to the new entry point. A kernel-mode caller (the shell) returns to
  its loop for one turn and the next scheduler tick enters the new image.
- File descriptors returned by `SYS_OPEN` are non-negative small integers;
  `-1` means failure.

Errors are not split into an `errno` value. Programs that need to distinguish
failure causes must probe with `SYS_STAT` or `SYS_ACCESS`; otherwise all
failures are reported uniformly as `-1`.

### Pointer arguments

Pointers passed from user mode must reference the caller's own address space.
The kernel validates that a buffer or string is entirely below `KERNEL_BASE`
and that every page in the range is user-accessible before copying. A failed
validation returns `-1` and the kernel never dereferences the raw pointer.

- `SYS_WRITE`/`SYS_READ` validate the whole buffer, including `count == 0`.
- `SYS_STAT` validates the destination `vfs_stat_t` buffer.
- `SYS_EXEC_WITH_ARGS_ENV` validates the `argv`/`envp` arrays, their counts
  (at most 64 entries each) and every string those arrays reference, including
  the terminating null entry, before loading the image.

## Syscall numbers

Numbers are stable once released. The complete list lives in
`kernel/include/arch/x86_64/syscall.h`; the groups are:

| Range | Purpose |
| --- | --- |
| 0–8 | Process, I/O, and VFS basics (`exit`, `write`, `read`, `getpid`, `yield`, `open`, `close`, `stat`, `unlink`) |
| 9–14 | Image replacement, process creation, waiting, signals (`exec`, `exec_with_args`, `fork`, `wait`, `kill`, `signal`) |
| 15–23 | Pipes, memory, process groups, protection (`pipe`, `mmap`, `munmap`, `setsid`, `setpgid`, `getpgid`, `tcgetpgrp`, `tcsetpgrp`, `mprotect`) |
| 24–26 | Dynamic loading (`dlopen`, `dlsym`, `dlclose`) |
| 27–33 | Capabilities and IPC |
| 34–61 | Native numbers used by the musl adapter (`brk`, `arch_prctl`, `openat`, `lseek`, `fstat`, `clock_gettime`, `nanosleep`, signals, `futex`, `clone`, and related calls) |
| 62 | `SYS_EXEC_WITH_ARGS_ENV`, a NovaT extension |
| 63–66 | File operations and synchronization (`rename`, `mkdir`, `fsync`, `msync`) |

File-backed `mmap` supports both `MAP_SHARED` and `MAP_PRIVATE`.
`MAP_SHARED` mappings share frames by file path and page offset; `msync` and
`munmap` write writable pages back. `MAP_PRIVATE` mappings take private copies
that never write back to the file. Each task has a fixed 32-region VMA table
supporting grow-down mappings and split/merge on partial `munmap`/`mprotect`.

`SYS_EXEC_WITH_ARGS_ENV` takes `path`, `argc`, `argv`, `envc`, `envp` in
`RDI`, `RSI`, `RDX`, `R10`, `R8`. `SYS_EXEC` and `SYS_EXEC_WITH_ARGS` are the
short forms with no environment (and, for `SYS_EXEC`, no arguments).

### Credentials and file modes

The ABI exposes `SYS_GETUID`, `SYS_GETEUID`, `SYS_GETGID`, and `SYS_GETEGID`,
and `vfs_stat_t` carries `mode`, `uid`, and `gid` fields. They are not a
security boundary today: every task reports `0`, VFS opens do not check owner or
mode, `SYS_ACCESS` validates that the mode argument is in range and checks the
execute bit (but does not enforce full ownership semantics), and only memfs
applies a coarse write-bit check. The T3 model is a single-user, trusted
console; programs must not use these values for authorization. See
[SECURITY_MODEL.md](SECURITY_MODEL.md).

## Initial process image

When an ELF image is loaded, the kernel places a Linux-style argument block at
the top of the user stack, near `0x7FFF0000`:

```bash
rsp -> argc
       argv[0..argc-1], NULL
       envp[0..envc-1], NULL
        auxv entries (AT_PHDR, AT_PHENT, AT_PHNUM, AT_ENTRY, AT_BASE,
                      AT_NOVAT_MAIN_BASE, AT_UID, AT_EUID, AT_GID, AT_EGID,
                      AT_SECURE, AT_NULL)
       argv/envp strings
```

The stack pointer is 16-byte aligned for the entry call. For compatibility with
the historical NovaT entry convention, `RDI`, `RSI` and `RDX` are also set to
`argc`, `argv` and `envp`. `_start` helpers in `user_prog/` use this layout to
call `main(argc, argv, envp)` and terminate with `SYS_EXIT`.

The shell passes `PATH=/bin`, `HOME=/` and `USER=root` by default and keeps its
environment in `env`/`setenv`/`unsetenv`; `exec <program> [args...]` resolves
bare names through `PATH` and forwards the session environment to
`SYS_EXEC_WITH_ARGS_ENV`.
