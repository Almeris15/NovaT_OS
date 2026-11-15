# NovaT_OS Status Matrix

**Release gate:** `make smoke-test` — clean build + bounded headless QEMU run that must
observe the serial `[shell] ready` marker within 60 seconds. The dedicated user-mode
check is `make test`; it additionally requires hello output and task-exit markers.

Status levels:

- **implemented** — source code exists and compiles without errors
- **initialized in boot** — initializer is called from `kmain_init()` during normal boot
- **tested end-to-end** — verified by the relevant QEMU test (`make smoke-test` or `make test`)

| Subsystem / Feature | Implemented | Initialized in Boot | Tested End-to-End | Notes |
| --------------------- | :-----------: | :-------------------: | :------------------------------: | ------- |
| BIOS bootloader (SeaBIOS LBA) | Yes | Yes | Yes | Reaches shell-ready marker |
| UEFI bootloader (OVMF removable media) | Yes | N/A | Yes | `make uefi-smoke-test` |
| 64-bit kernel (long mode, paging) | Yes | Yes | Yes | Linked at 1 MiB |
| GDT / IDT | Yes | Yes | Yes | IDT installed during boot |
| Serial console (COM1) | Yes | Yes | Yes | `[shell] ready` marker via serial |
| VGA text console | Yes | Yes | Yes | Front page displayed during boot |
| Paging / frame allocator (VMM) | Yes | Yes | Yes | `paging_init_allocator()` + `vmm_init()` |
| Kernel heap allocator | Yes | Yes | Yes | `heap_init()` called, 256 KB mapped |
| Block cache layer | Yes | Yes | Yes | `block_cache_init()` called |
| Block device layer | Yes | Yes | Yes | `block_init()` called |
| ATA PIO / DMA driver | Yes | Yes | Yes | `ata_init()`, `ata_register_block_device("ata0")` |
| Btrfs filesystem (Phase 1 CoW) | Yes | Yes | No | `btrfs_init()` called, but not mounted; read-only root |
| Device filesystem (devfs) | Yes | Yes | No | `devfs_init()` called, /dev nodes registered |
| Virtual filesystem (VFS) | Yes | Yes | Yes | `vfs_init()` called from `kmain_init()`; devfs + memfs mounted under VFS |
| Syscall dispatch table | Yes | Yes | Yes | `syscall_init()` called from `kmain_init()`; EFER.SCE + MSRs configured |
| User mode / ring 3 transitions | Yes | Yes | Yes (`make test`) | QEMU test verifies hello entry, `sys_write`, task exit, and shell scheduling. |
| Task / scheduler | Yes | Yes | Yes | `scheduler_bootstrap()` called, creates tasks |
| Timer IRQ (IRQ0 / PIT) | Yes | Yes | Yes | IRQ0 unmasked (`pic_set_masks(0xFE, 0xFF)`); timer ISR drives scheduler_tick |
| Preemptive multitasking (timer-driven) | Yes | Yes | Yes | Timer IRQ0 unmasked during boot; scheduler_tick runs on each tick; verified by smoke-test with timer IRQs firing and context switches |
| Signals | Yes | Yes | No | `signal_init()` called in `scheduler_bootstrap()`, `signal_deliver()` wired in `scheduler_tick()`. Framework complete, no end-to-end signal delivery test. |
| Copy-on-write fork | Yes | Yes | No | `cow_init()` called in `scheduler_bootstrap()`, `sys_fork()` implemented, page fault handler routes to `cow_handle_fault()`. Not end-to-end tested. |
| Demand paging | Yes | No | No | Page fault handler exists with stack/heap demand-paging logic. Not exercised in normal boot; no user-mode program triggers page faults. |
| Pipes / IPC | Yes | No | No | `sys_pipe()` → `pipe_create()`, VFS routes pipe FDs. Framework complete, no end-to-end pipe test. |
| ELF loader (user programs) | Yes | Yes | Yes (`make test`) | Embedded hello is loaded by `elf_load_from_memory()` and executed in ring 3. |
| Keyboard IRQ (IRQ1) | Yes | Yes | No | Handler installed and unmasked |
| GDB / kgdb debugging | Yes | No | No | `kernel/kgdb.c` exists, excluded from default build |
| kdump crash dump | Yes | No | No | `kernel/kdump.c` exists, excluded from default build |
| User programs packaged in image | No | No | No | Built separately via `user_prog/Makefile` |

## Verified by smoke-test (the sole release gate)

The following are verified by `make smoke-test`:

1. Clean kernel build (all C + asm sources compile and link)
2. Bootable BIOS disk image (`build/os.img`) created
3. QEMU boots the image in headless mode (SeaBIOS, `pc`, TCG, `qemu64`, 128 MiB, IDE raw disk)
4. Serial `[shell] ready` marker appears within 60 seconds
5. No panic / triple fault / fatal exception detected

## Not verified (honestly marked)

The following subsystems have code present but are **not** verified by smoke-test:

| Area | Limitation | Verified by smoke-test? |
| ------ | ----------- | ------------------------- |
| Copy-on-write fork | `cow_init()` called in `scheduler_bootstrap()`, `sys_fork()` implemented, page fault handler routes to `cow_handle_fault()`. Not end-to-end tested (no user-mode fork()). | No |
| Demand paging | Page fault handler exists with stack/heap demand-paging logic. Not exercised in normal boot; no user-mode program triggers page faults. | No |
| Btrfs mounted as root filesystem | `btrfs_init()` called, `btrfs_register_vfs()` registers it with VFS, but not mounted as root. Read-only root for Phase 1. | No |
| Signals | `signal_init()` called in `scheduler_bootstrap()`, `signal_deliver()` wired in `scheduler_tick()`. Framework complete, no end-to-end signal delivery test. | No |
| Pipes / IPC | `sys_pipe()` → `pipe_create()`, VFS routes pipe FDs. Framework complete, no end-to-end pipe test. | No |
| Disk I/O DMA | DMA implemented but needs testing; PIO fallback only. | No |
| User programs packaged in image | Built separately via `user_prog/Makefile`; not packaged into OS image. Static linking only, no dynamic loader. | No |
| Stack | Auto-growth implemented up to 8MB via page fault handler; no guard page beyond stack top. | No |
| Network | Not implemented. | No |
| Power management | No ACPI sleep states implemented. | No |
| Multi-extent optimization | Reads spanning many extents not yet optimized. | No |
| Out-of-memory handling | No graceful OOM handling; no OOM killer. | No |
| Windows build | Windows build script skips kernel compilation; cross-compiler unavailable on Windows host. | No |

### Rule for this section

When a limitation is resolved, **move the row to Section "Revision History"** (or an appropriate "Resolved" section) and **delete the row from this table**. Do not leave resolved items here.

## Build toolchain verification

The Docker image `novatos-build` (built from `Dockerfile`) provides a verified, reproducible toolchain:

- **Verified:** `docker build -t novatos-build .` succeeds on Ubuntu 26.04 base
- **Toolchain in image:** GCC 15.2, binutils 2.46, NASM 3.01, QEMU 10.2.1
- **Verified end-to-end:** `docker run --rm -v $(pwd):/src novatos-build make` builds `build/os.img`; `make run` / `make run-serial` / `make smoke-test` all work inside the container
- **Usage:** `docker run --rm -v /c/Users/pierr/Documents/GitHub/NovaT_OS:/src novatos-build make` (Windows) or `docker run --rm -v $(pwd):/src novatos-build make` (Linux/macOS)

## Resolved

| Area | Verification |
| ------ | ------------ |
| Embedded hello ring-3 execution | `make test` observes the full hello output, task exit, and `[shell] ready` in QEMU. |

## Known limitations

- BIOS and UEFI are verified in QEMU only; no physical hardware tested
- User programs built separately, not packaged into boot image
- `make iso` is not a validated boot path
- No dynamic linking for user programs (static only)
- DMA needs testing
- Page faults in user mode sometimes panic instead of handling gracefully
- Preemptive multitasking IS active: Timer IRQ0 unmasked during boot; scheduler_tick runs on each tick.
