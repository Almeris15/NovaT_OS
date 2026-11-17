# Implementation Notes

This page describes the state of the source tree, not a claim that every subsystem runs in the booted OS. The verified end-to-end behavior is limited to building the separate BIOS/UEFI images and reaching the interactive shell in the documented QEMU profiles.

## Source areas

- `bootloader/boot.asm`: custom BIOS boot code.
- `bootloader/uefi_loader.c`: UEFI application that loads the kernel, normalizes the memory map, and exits boot services.
- `kernel/kernel.c`: normal kernel entry and initialization sequence.
- `kernel/shell.c`: interactive shell.
- `kernel/idt.*`, `kernel/pic.*`, `kernel/timer.*`: exception and interrupt code. Timer IRQ0 is left masked because of a known double-fault problem.
- `kernel/task.*`, `kernel/usermode.*`, `kernel/elf.*`, `kernel/syscall.*`: task, user-mode, ELF, and syscall implementation code.
- `kernel/block.*`, `kernel/drivers/ata.*`, `kernel/fs/vfs.*`, `kernel/fs/btrfs.*`: storage and filesystem implementation code.
- `user_prog/`: separate user-program source tree and build.

## Boot-integrated behavior

Both tested firmware paths establish enough CPU state to run the kernel and shell in QEMU. A subsystem being compiled into the full kernel is not evidence that it is initialized or usable. In particular, the normal boot path does not currently initialize the block/ATA driver, VFS, or syscall interface, and does not mount Btrfs.

The shell smoke test does not establish that `exec`, signals, pipes, device files, demand paging, or filesystem operations work. IRQ0 remains masked, so timer-driven preemption and timer-backed sleep are not available.

## User programs

The user programs are compiled separately:

```bash
make -C user_prog
```

The generated files are placed under `user_prog/build/`. The root image build does not copy them into the OS image. The user-program ABI and kernel execution path should be treated as experimental until a documented install step and end-to-end tests are added.

## Syscall interface

Syscall definitions and dispatch code are in `kernel/syscall.h` and `kernel/syscall.c`. The syscall initializer is not called during normal boot, so definitions in source should not be read as available shell functionality. Consult the current header for the current numeric assignments; old syscall numbers and counts in previous documentation were incorrect.

## Build and test

```bash
make clean && make
make run
```

The root Makefile uses host GNU tools by default, configurable through Make variables. `make run` invokes the configured QEMU executable with the BIOS raw image as an IDE disk; `make uefi-smoke-test` tests the separate FAT image under OVMF. The supported smoke-test result is reaching the interactive shell; it does not imply subsystem test coverage.

For all current limitations and next acceptance criteria, see [Project Status](PROJECT_STATUS.md) and [Roadmap](../ROADMAP.md).
