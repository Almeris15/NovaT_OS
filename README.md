# NovaT_OS

NovaT_OS is an experimental x86-64 operating system project. The currently verified boot path is the custom BIOS loader in headless QEMU, reaching the interactive kernel shell. UEFI boot and physical hardware have not been verified.

## What works today

- The root build produces a raw BIOS disk image.
- The image boots through the project loader in the documented local QEMU profile and reaches the shell.
- The normal boot path leaves timer IRQ0 masked because timer delivery has caused a double fault.

Scheduler, user-mode, syscall, storage, VFS, and filesystem code is present in the source tree, but parts of it are not initialized by normal boot and have not been validated end-to-end. Treat these as development work, not working OS features.

## Build and run

The root `Makefile` builds the kernel image; it does not build or install user programs.

```bash
make clean && make
make run
```

The build currently expects NASM, GNU Make, and the cross-compiler path configured in the `Makefile`. The run target prefers `../qemu/build/qemu-system-x86_64` when present, otherwise it uses the configured system QEMU path. To see serial output, use `make run-serial`.

User-program sources have a separate build in [`user_prog/`](user_prog/). Building them does not add them to the OS image; end-to-end execution from the shell is not currently verified.

## Documentation

- [Project status](docs/PROJECT_STATUS.md): verified behavior and limitations
- [Roadmap](docs/ROADMAP.md): milestones toward VM and bare-metal boot
- [Quick start](docs/QUICK_START.md): current build and QEMU smoke-test workflow
- [Deployment limitations](docs/DEPLOYMENT.md): supported and unsupported boot media
- [Implementation notes](docs/IMPLEMENTATION.md): source-tree map and integration status
- [User-mode notes](docs/USER_MODE_GUIDE.md): experimental code and validation gaps
- [Btrfs implementation notes](docs/BTRFS_IMPLEMENTATION.md)
- [Btrfs quick reference](docs/BTRFS_QUICK_REFERENCE.md)
- [User-program sources](user_prog/README.md)

## Current limitations

- The working bootloader is BIOS-based; there is no UEFI loader.
- No physical reference machine has been tested. Generic bare-metal compatibility is not claimed.
- Timer-based preemption is disabled.
- Normal boot does not initialize the block/ATA and VFS stack or mount Btrfs.
- User programs are built separately and are not packaged into the boot image.
- `make iso` and `make bootable` produce artifacts but do not establish supported CD/USB boot paths. See [deployment limitations](docs/DEPLOYMENT.md).

The intended end goal and acceptance criteria are in the [roadmap](docs/ROADMAP.md).
