# musl port for NovaT_OS (Phase 1: static)

Status: kernel support **implemented** (syscalls 34–60, PIE/TLS/AUXV loader,
brk, arch_prctl). User-space musl build is scripted but not yet vendored.

## What works

- Static musl binaries (`-static`) using: `write`, `exit_group`, `mmap`
  (anonymous), `munmap`, `mprotect`, `brk`, `arch_prctl(SET_FS)`,
  `set_tid_address`, `openat(AT_FDCWD)`, `close`, `read`, `lseek`,
  `fstat`, `clock_gettime`, `nanosleep`, `uname`, `readv`/`writev`,
  `dup`/`dup2`, `access`, `madvise` (noop), `sigaltstack` (stub),
  `rt_sigaction`/`rt_sigprocmask` (minimal), `futex` (single-threaded
  stub), `getuid`/`getgid` (0), `gettid` (= pid).
- PIE (`ET_DYN`) loading at fixed `ELF_PIE_BASE` (`0x1000000`).
- Linux-style initial stack (`argc/argv/envp/auxv`) plus legacy
  `rdi=argc, rsi=argv` registers, so old binaries keep working.
- `PT_TLS` / `PT_INTERP` detection (logged; dynamic linking still uses
  `user_prog/ldso`).

## What is stubbed (Phase 2)

- `clone` returns `-ENOSYS` (no threads; musl runs single-threaded).
- `ioctl` returns `-1` (only `TIOCGWINSZ` planned).
- `openat` only honors `AT_FDCWD`; relative dirfd fails.
- `mmap` only `MAP_ANONYMOUS`; file-backed mapping ignored.
- Signal masking is a noop; `fstat` on Btrfs fds returns generic mode.

## Build

```sh
cd user_prog/musl
sh fetch-musl.sh            # downloads musl 1.2.5, verifies SHA256, overlays syscall_arch.h
sh build-musl.sh            # builds sysroot/lib/libc.a with the repo cross-compiler
```

Then compile the smoke test (from `user_prog/`):

```sh
$CC -static -nostdlib -Ttext=0x400000 \
  -I musl/sysroot/include musl/sysroot/lib/crt1.o \
  hello_musl.c musl/sysroot/lib/libc.a -o build/hello_musl
```

Copy `build/hello_musl` onto the OS image and `exec /hello_musl`.

## Key file

- `syscall_arch.h` — NovaT ABI overlay (`num=%rax`, args
  `%rsi,%rdx,%r10,%r8,%r9`) with `__NR_*` → `SYS_*` mapping. Must match
  `kernel/arch/x86_64/syscall.h` numbers 34–60.
- `novatos.config` — pinned version + flags.
- `fetch-musl.sh` / `build-musl.sh` — reproducible vendoring/build.

## Kernel side

- `kernel/arch/x86_64/syscall.{h,c}` — syscalls 34–60.
- `kernel/include/task/task.h`, `kernel/task/task.c` — `brk/fs_base/tid/uid/gid`.
- `kernel/fs/vfs.{c,h}` — `vfs_lseek/fstat/dup/dup2`.
- `kernel/include/exec/elf.h`, `kernel/exec/elf.c` — PIE, TLS/INTERP,
  AUXV stack, brk seeding.
- `docs/MUSL_PORTING.md` — full design + verification checklist.
