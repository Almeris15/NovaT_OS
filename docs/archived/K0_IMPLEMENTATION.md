# K0 Memory Management Hardening

**Status:** implemented and gated by `make memory-test` (see
[STATUS_MATRIX.md](../STATUS_MATRIX.md)).

K0 covers the allocator error paths and the user/kernel memory boundary. The tests
are split by privilege: `kernel/mm/memtest.c` drives allocator states that ring 3
cannot reach, and `user_prog/mtest.c` runs destructive fault cases in child
processes so one fault cannot abort the remaining suite.

## Components

### Controlled OOM (`kernel/mm/oom_handler.{c,h}`)

`oom_check_frames(n)` compares the requested frame count with
`paging_free_frames()` and returns `OOM_OK` or `OOM_NOFRAMES`. The VMM calls it
before allocating a frame for a demand-paged stack page or a CoW copy. On
`OOM_NOFRAMES` the faulting task receives SIGBUS through
`terminate_user_memory_fault()`; the kernel does not dereference a null frame.

`OOM_PAGE_TABLE` and `OOM_GUARD_PAGE` are reserved codes. Page-table and kernel-heap
exhaustion still panic because no caller can recover from them yet.

`oom_init()` runs from `vmm_init()` and logs the free-frame watermark. It does not
register callbacks; the VMM owns the signal policy because it knows whether the
fault came from the stack, a CoW page, or an invalid access.

### Kernel allocator self-test (`kernel/mm/memtest.c`)

Built only with `MEMORY_TEST=1`. It asserts that:

- a frame can be allocated and freed;
- a second free of the same frame is rejected;
- freeing a reserved frame (`0x00100000`) and an invalid frame is rejected;
- an 8 MiB `malloc` from the 4 MiB kernel arena returns NULL;
- a duplicate heap free is ignored and the block can be reused afterwards.

Success is the marker `[memtest] kernel allocator self-test PASSED`; failures print
`FAILED` and the gate script rejects them.

### User-mode fault injection (`user_prog/mtest.c`)

Each signal case runs in a forked child; the parent checks `wait()` status.

| Case | Expected result |
| ---- | --------------- |
| Write below the stack bound (guard page) | SIGSEGV |
| Read an unmapped user address | SIGSEGV |
| Read a kernel address from ring 3 | SIGSEGV, never a kernel panic |
| Execute an NX anonymous page | SIGSEGV |
| Pass a kernel pointer to `write`/`read`/`mmap` | syscall returns an error |
| `mmap` or `mprotect` with `PROT_WRITE\|PROT_EXEC` | `MAP_FAILED` / `-1` |
| `munmap` the same range twice, then reuse the address | harmless no-op, fresh zero page |
| Exhaust every frame, then demand-fault the lowest stack page | `mmap` returns `MAP_FAILED`, stack fault delivers SIGBUS |

### Gate driver (`scripts/shell/memory-test.sh`)

Boots the `MEMORY_TEST=1` image on SeaBIOS `pc` with `qemu64,+smep`, 64 MiB RAM by
default, and no display. It requires every pass marker, rejects any panic, triple
fault, fatal exception, or `FAILED` marker, and confirms QEMU is still alive after
the markers appear.

## Running

```bash
make memory-test
```

Build products and logs go to `build/memory/` (`log/serial.log`,
`log/qemu-memory.log`). The target writes `build/memory/log/versions.txt` with the
commit, dirty state, and tool versions.

## Measured coverage and limits

Tested: controlled OOM at stack demand paging and `mmap`, NX/W^X rejection,
kernel-pointer rejection at fault and syscall boundaries, guard page, duplicate
unmap, and the heap/allocator error paths above.

Not tested: SMAP (deferred; no `stac`/`clac` user-copy layer), kernel page-table
exhaustion recovery, page-table teardown under long-run leak stress, and physical
hardware behaviour.
