# NovaT_OS Status Matrix

**Release gate:** `make smoke-test` — clean build + bounded headless QEMU run that must
observe the serial `[shell] ready` marker within 60 seconds. Any claim of "tested
end-to-end" must be backed by this test.

Status levels:
- **implemented** — source code exists and compiles without errors
- **initialized in boot** — initializer is called from `kmain_init()` during normal boot
- **tested end-to-end** — verified by `make smoke-test` reaching `[shell] ready`

| Subsystem / Feature | Implemented | Initialized in Boot | Tested End-to-End (smoke-test) | Notes |
|---------------------|:-----------:|:-------------------:|:------------------------------:|-------|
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
| Virtual filesystem (VFS) | Yes | No | No | `vfs_init()` exists but is NOT called from `kmain_init()` |
| Syscall dispatch table | Yes | No | No | `syscall_init()` exists but is NOT called from `kmain_init()` |
| User mode / ring 3 transitions | Yes | No | No | Code exists, not wired into boot |
| Task / scheduler (cooperative) | Yes | Yes | Yes | `scheduler_bootstrap()` called, creates tasks |
| Timer IRQ (IRQ0 / PIT) | Yes | No | No | Handler installed but IRQ0 stays **masked** (`pic_set_masks(0xFD, 0xFF)`) |
| Preemptive multitasking (timer-driven) | No | No | No | Timer IRQ never unmasked during boot |
| Keyboard IRQ (IRQ1) | Yes | Yes | No | Handler installed and unmasked |
| Copy-on-write fork | Yes | No | No | Code exists, not exercised in boot |
| Demand paging | Yes | No | No | Code exists, not exercised in boot |
| Signals | Yes | No | No | Framework exists, not initialized in boot |
| Pipes / IPC | Yes | No | No | Framework exists, not initialized in boot |
| ELF loader (user programs) | Yes | No | No | Code exists, not called from boot |
| User programs packaged in image | No | No | No | Built separately via `user_prog/Makefile` |
| GDB / kgdb debugging | Yes | No | No | `kernel/kgdb.c` exists, excluded from default build |
| kdump crash dump | Yes | No | No | `kernel/kdump.c` exists, excluded from default build |

## Verified by smoke-test (the sole release gate)

The following are verified by `make smoke-test`:
1. Clean kernel build (all C + asm sources compile and link)
2. Bootable BIOS disk image (`build/os.img`) created
3. QEMU boots the image in headless mode (SeaBIOS, `pc`, TCG, `qemu64`, 128 MiB, IDE raw disk)
4. Serial `[shell] ready` marker appears within 60 seconds
5. No panic / triple fault / fatal exception detected

## Not verified (honestly marked)

The following subsystems have code present but are **not** verified by smoke-test:
- VFS (`vfs_init()` not called from boot)
- Syscalls (`syscall_init()` not called from boot)
- User mode / ring 3 execution
- Preemptive multitasking (timer IRQ0 masked during boot)
- Copy-on-write fork
- Demand paging
- Btrfs mounted as root filesystem (initialized but not mounted)

## Known limitations

- BIOS and UEFI are verified in QEMU only; no physical hardware tested
- Timer-based preemption is disabled (IRQ0 masked)
- Normal boot does not initialize VFS or syscalls
- User programs built separately, not packaged into boot image
- `make iso` is not a validated boot path
- No dynamic linking for user programs (static only)
- DMA needs testing
- Page faults in user mode sometimes panic instead of handling gracefully
