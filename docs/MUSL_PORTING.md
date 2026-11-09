# musl Porting Guide — NovaT_OS

**Status:** Phase 1 kernel support implemented; musl user-space vendoring scripted.
**Scope:** static musl binaries (`-static`). Dynamic linking (`ld.so` + musl
`libc.so`) is Phase 2 and reuses `user_prog/ldso`.

---

## 1. Design decision

NovaT_OS keeps its **native syscall numbers** (0–33 legacy, 34–60 musl
extension) instead of adopting Linux numbers. musl is adapted via a single
overlay header (`user_prog/musl/syscall_arch.h`) that:

1. emits the NovaT register layout (`num=%rax`, args
   `%rsi,%rdx,%r10,%r8,%r9`), and
2. maps the Linux `__NR_*` numbers musl emits to NovaT `SYS_*`.

This keeps existing `user_prog/libc` binaries working unchanged and avoids a
dual-ABI dispatcher in the kernel. The mapping table lives in
`__novatos_map_nr()` — keep it in sync with
`kernel/arch/x86_64/syscall.h`.

## 2. Kernel changes (done)

| Area | Files | What |
| ---- | ----- | ---- |
| Syscall numbers | `kernel/arch/x86_64/syscall.h` | `SYS_BRK`…`SYS_CLONE` (34–60), `ARCH_SET_FS/GET_FS`, `AT_FDCWD`, `SEEK_*` |
| Syscall impl | `kernel/arch/x86_64/syscall.c` | `sys_brk`, `sys_arch_prctl`, `sys_openat`, `sys_lseek`, `sys_fstat`, `sys_exit_group`, `sys_set_tid_address`, `sys_clock_gettime`, `sys_nanosleep`, `sys_rt_sigaction/procmask`, `sys_ioctl` (stub), `sys_access`, `sys_dup/dup2`, `sys_futex` (ST stub), `sys_uname`, `sys_readv/writev`, `sys_madvise`, `sys_sigaltstack`, `sys_gettid`; `clone` → `-ENOSYS`; `fork` inherits brk/TLS |
| Task state | `kernel/include/task/task.h`, `kernel/task/task.c` | `brk_base/brk_current/fs_base/tid_address/uid/gid` |
| VFS | `kernel/include/fs/vfs.h`, `kernel/fs/vfs.c` | `vfs_lseek/fstat/dup/dup2` (memfs + btrfs + devices) |
| ELF loader | `kernel/include/exec/elf.h`, `kernel/exec/elf.c` | Accept `ET_DYN` at `ELF_PIE_BASE`, `PT_TLS`/`PT_INTERP`/`PT_GNU_STACK` handling, brk seeding, Linux initial-stack image (`argc/argv/envp/auxv`: `AT_PHDR/PHENT/PHNUM/ENTRY/UID/EUID/GID/EGID/SECURE`) + legacy `rdi/rsi` |

### 2.1 brk

Per-task break, base seeded to first page-aligned address after the loaded
image (min `0x800000`), cap `0x4000000`. `brk(0)` queries; grow maps zeroed
frames (`PTE_PRESENT|PTE_USER|PTE_WRITE`); shrink unmaps/frees.

### 2.2 arch_prctl / TLS

`ARCH_SET_FS` stores `task->fs_base` and writes `MSR_FS_BASE (0xC0000100)`;
`ARCH_GET_FS` copies it out. `GS` returns error (unused in Phase 1). musl's
`__set_thread_area` path must resolve to `SET_FS` — verified via the
`syscall_arch.h` mapping of `__NR_arch_prctl (158)` and `157`.

### 2.3 Stack image

`elf_load_with_args()` builds **both** ABIs:

- legacy: `rdi=argc, rsi=argv`;
- musl/Linux: `rsp -> argc, argv[], NULL, envp[NULL], auxv[], AT_NULL`,
  with `rsp` 16-byte aligned by construction (`argv_ptr` arithmetic keeps
  8-byte slots; total frame is a multiple of 8 — add padding if musl
  `movaps` faults are observed).

`task->context.rsp/rbp` point at the frame; `user_stack_top` is raised if
needed.

## 3. musl user-space port (scripted)

| File | Purpose |
| ---- | ------- |
| `user_prog/musl/syscall_arch.h` | ABI overlay + `__NR_*` map (copy over `musl/arch/x86_64/syscall_arch.h`) |
| `user_prog/musl/novatos.config` | Pinned musl 1.2.5 + SHA256 + flags |
| `user_prog/musl/fetch-musl.sh` | Download, verify, untar, overlay |
| `user_prog/musl/build-musl.sh` | `./configure --target=x86_64 --disable-shared`, `make install` to `sysroot/` |
| `user_prog/hello_musl.c` | Smoke test (TLS, malloc/brk/mmap, uname, clock_gettime) |
| `user_prog/Makefile` | `musl-fetch`, `musl`, `musl-check`, `musl-hello` targets |

Build flow is documented in `user_prog/musl/README.md`.

## 4. Verification checklist

Kernel-side (no musl tarball needed):

- [ ] `grep -n SYS_BRK kernel/arch/x86_64/syscall.h` shows 34–60 block.
- [ ] `user_prog/musl/syscall_arch.h` numbers match the header above.
- [ ] Cross-compile kernel (`make clean && make`) with zero new warnings in `syscall.c`, `elf.c`, `vfs.c`, `task.c`.

With musl vendored (Linux host with cross-compiler):

- [ ] `sh fetch-musl.sh && sh build-musl.sh` → `sysroot/lib/libc.a`.
- [ ] `make musl-hello` → `user_prog/build/hello_musl`.
- [ ] `readelf -h hello_musl` shows `ET_EXEC` (or `ET_DYN` with `-pie`) x86-64, entry ≈ `0x400000` (EXEC) or `0x1000000+` (PIE).
- [ ] In QEMU: `exec /hello_musl` prints `PASS` on serial.
- [ ] Unknown-syscall trap: `[syscall] Unknown syscall` should not appear for the smoke test; if it does, add the `__NR_*` to `__novatos_map_nr()` + kernel handler.

## 5. Known limits → Phase 2

1. `clone` → `-ENOSYS` (no pthreads); port `libstd`/threads after scheduler TLS-per-thread.
2. `mmap` anonymous-only; file-backed `mmap` + demand paging from Btrfs extents.
3. `openat` `AT_FDCWD`-only; `fstat` on Btrfs fds is generic; per-fd path table needed.
4. `ioctl` stub; add `TIOCGWINSZ` + tty ioctls for interactive musl programs.
5. Errors return `-1` (musl sees `EPERM`); map to `-EINVAL/-ENOENT/…` per call.
6. No `VDSO`; `clock_gettime` is a real syscall (fine for Phase 1).
7. Dynamic linking: wire `PT_INTERP` → `user_prog/ldso` + musl `libc.so`/`ld-musl`.

## 6. File map

```bash
kernel/arch/x86_64/syscall.{h,c}   Gates 34-60 + handlers
kernel/include/task/task.h         brk/TLS fields
kernel/task/task.c                 init
kernel/include/fs/vfs.h            helpers decl
kernel/fs/vfs.c                    lseek/fstat/dup
kernel/include/exec/elf.h          PIE/AUXV consts + loader decls
kernel/exec/elf.c                  PIE/TLS/INTERP/AUXV/brk
user_prog/musl/                    port (overlay, scripts, config, README)
user_prog/hello_musl.c             smoke test
user_prog/Makefile                 musl-* targets
docs/MUSL_PORTING.md               this file
```
