# NovaT_OS Status Matrix

**Last verified:** 2026-11-16

**Release gates**

- `make smoke-test` clean-builds the BIOS image and requires the normal kernel-mode
  shell to print `[shell] ready` within 60 seconds.
- `make test` runs the embedded user-mode integration profile and asserts hello output,
  fork/CoW isolation, demand paging, child-to-parent pipe transfer, ring-3 signal
  handling and return, task exit, and shell readiness.
- `make uefi-smoke-test` builds and boots the removable-media image with OVMF.

Status meanings: **Implemented** means code exists; **Initialized in boot** means the
normal boot path calls its initializer or registration routine; **Tested end-to-end**
means the named QEMU test exercises the behavior. “Partial” means the test covers a
specific path, not the subsystem as a whole.

| Subsystem / feature | Implemented | Initialized in boot | Tested end-to-end | Evidence / limitation |
| ------------------- | :----------: | :-----------------: | :---------------: | --------------------- |
| BIOS bootloader (SeaBIOS) | Yes | Yes | Yes | `make smoke-test` reaches `[shell] ready`. |
| UEFI removable-media boot | Yes | N/A | Yes | `make uefi-smoke-test` with OVMF. |
| 64-bit kernel, GDT and IDT | Yes | Yes | Yes | Normal boot and the user-mode profile run in QEMU. |
| Serial console (COM1) | Yes | Yes | Yes | Used for boot and integration-test assertions. |
| VGA text console | Yes | Yes | Yes | Boot front page and shell output. |
| Paging and physical-frame allocator | Yes | Yes | Partial | Allocates from enabled usable firmware ranges and reserves boot artifacts/MMIO; `make test` exercises user-page allocation, CoW, stack guards, and anonymous mmap/munmap. Reserved/double-free and malformed-map cases are not fault-injected. |
| User address-space teardown | Yes | On demand | Partial | `make test` verifies 16 repeated fork/wait teardown cycles, exercising user-page and page-table reclamation; long-run leak/stress behavior is not established. |
| Kernel heap | Yes | Yes | Partial | Boot maps 256 KiB at the heap base; allocator metadata describes a 4 MiB arena. |
| Block cache | Yes | Yes | No | Initialized at boot; no disk-backed filesystem read is asserted. |
| Block-device layer | Yes | Yes | No | Initialized at boot; registered-device I/O is not covered by the release tests. |
| ATA PIO / DMA | Yes | Yes | No | Driver is initialized and registered; DMA and hardware I/O remain unverified. |
| Btrfs | Yes | Yes | No | Registered with VFS, but not mounted as root or exercised against a Btrfs image. |
| DevFS | Yes | Yes | No | Initialized and mounted at `/dev`; device-node I/O is not asserted. |
| VFS | Yes | Yes | Partial | Pipe descriptors are routed through VFS; ordinary filesystem operations are not covered. |
| Syscall dispatch | Yes | Yes | Yes | Embedded user program exercises write, fork/wait, pipe, signal and exit paths. |
| Syscall argument forwarding (4–6) | Yes | Yes | Yes | `make test` exercises all six arguments through anonymous `mmap`, including fixed-address flags and rejection of unsupported fd/offset values. |
| User mode / ring-3 transition | Yes | Yes | Yes (`make test`) | Embedded ELF enters ring 3 and returns to kernel scheduling. |
| Task scheduler | Yes | Yes | Partial | Integration test exercises task creation, blocking/exit and scheduling; fairness is not established. |
| PIT timer IRQ | Yes | Yes | Yes | IRQ0 is unmasked at scheduler start and drives `scheduler_tick()`. |
| Timer-driven preemption | Yes | Yes | Partial | Timer-driven task switches occur in QEMU; general kernel-task context switching and fairness are not validated. |
| Signals | Yes | Yes | Yes (`make test`) | Self-sent SIGUSR1 runs a handler at CPL3 and returns through `SYS_SIGRETURN`. |
| Fork and copy-on-write | Yes | Yes | Yes (`make test`) | Child writes shared data; parent verifies its original value after the CoW fault. |
| Demand paging | Yes | Yes | Yes (`make test`) | Test touches and verifies 32 KiB of user stack pages. |
| Pipes | Yes | On demand | Yes (`make test`) | Forked child writes a payload and parent verifies it. Reads are non-blocking. |
| ELF loading | Yes | Yes | Yes (`make test`) | Embedded hello ELF is loaded from memory and entered in ring 3. |
| Keyboard IRQ (IRQ1) | Yes | Yes | No | IRQ1 is unmasked at scheduler start; keyboard input is not yet verified by a release test. |
| KGDB remote stub | Yes | Yes | No | Compiled into the normal build and `kgdb_init()` is called; remote GDB session is untested. |
| Kdump infrastructure | Yes | No | No | Compiled, but `kdump_init()` is deliberately deferred. |
| Standalone user programs packaged in image | No | No | No | `user_prog/Makefile` builds them separately; only the embedded hello image is packaged. |

## What the tests do not establish

| Area | Current limitation |
| ---- | ------------------ |
| Btrfs root mount and disk reads | `btrfs_init()` registers the filesystem type; normal boot does not mount a Btrfs volume as `/`. |
| Disk I/O and DMA | ATA is initialized, but disk reads/writes, DMA, and physical-device behavior are not covered by the QEMU release tests. |
| DevFS device operations | `/dev` is mounted, but reads/writes through device nodes are not asserted. |
| Keyboard input | IRQ1 is enabled after handler setup, but end-to-end keyboard input is not covered by release tests. |
| Scheduler policy | Priority selection is implemented, but fairness and comprehensive kernel-task preemption are not verified. `task_sleep_ms()` currently ignores its duration and blocks without a timer wake deadline. |
| User page-fault policy | Demand allocation is restricted to the declared downward-growing user stack, with an 8 MiB limit and a bottom guard page. `make test` verifies guard-page rejection; other invalid user faults terminate the task, while kernel faults panic. VMA policy for arbitrary mappings is not implemented. |
| Signal contexts | The test covers a self-sent signal delivered at a syscall-return boundary. Delivery from asynchronous/timer or fault contexts is not established. |
| Pipe semantics | Reads are non-blocking; full writes fail. Endpoint lifetime/refcount behavior across process exit and fork is not comprehensively tested. |
| User-program ABI | The embedded hello path and six-argument anonymous `mmap` are tested. File-backed `mmap` and most standalone binaries remain unverified as executable programs. |
| Dynamic linking and disk `exec` | No verified dynamic loader or runtime loading of packaged programs. |
| IPC beyond pipes | Capability/message IPC APIs are not covered by the integration test. |
| OOM behavior | There is no verified graceful out-of-memory recovery or OOM killer. |
| Network and power management | Not implemented/verified as end-to-end features. |
| ISO boot path | `make iso` is not a validated boot path. |
| Physical hardware | BIOS and UEFI verification is in QEMU; physical machines are untested. |
| Windows kernel build | The Windows build script does not compile the kernel. |

## Build toolchain verification

The repository's `Dockerfile` uses Ubuntu 26.04 and installs host GCC/binutils, NASM,
QEMU, and image utilities. The project defaults to host tools when no cross-compiler
prefix is available, while allowing `CROSS_COMPILE` overrides. The configured
`novatos-build` container has been used for kernel builds and QEMU smoke tests; exact
package versions may change with the base image.

## Revision History

| Date | Changes |
| ---- | ------- |
| 2026-11-16 | Updated firmware-backed allocator, stack fault policy, teardown, syscall bridge, and Docker test evidence; retained limitations for OOM, malformed-map, and stress coverage. |
| 2026-11-15 | Reconciled boot initialization and test claims with current source and QEMU evidence; recorded CoW, demand paging, signal, and pipe integration coverage, the syscall argument 4–6 forwarding gap, and unverified filesystem/device limitations. |
| 2026-11-09 | Recorded the project status baseline for boot, kernel subsystems, and the build environment. |
