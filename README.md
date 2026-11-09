# NovaT_OS

NovaT_OS is an experimental x86-64 operating system project. The custom BIOS and UEFI loaders reach the interactive kernel shell in separate headless QEMU profiles. Physical hardware has not been verified.

## What works today

- The root build produces a raw BIOS disk image.
- The image boots through the project loader in the documented local QEMU profile and reaches the shell.
- The normal boot path leaves timer IRQ0 masked because timer delivery has caused a double fault.
- The BIOS loader passes a versioned E820 boot contract; the VM path has been tested with 32, 64, and 128 MiB RAM.
- The UEFI removable-media image uses OVMF and supplies the same normalized boot contract after exiting boot services.

Scheduler, user-mode, syscall, storage, VFS, and filesystem code is present in the source tree, but parts of it are not initialized by normal boot and have not been validated end-to-end. Treat these as development work, not working OS features.

## Build and run

The root `Makefile` builds the kernel image; it does not build or install user programs.

```bash
make clean && make
make clean && make
cd user_prog && make
cd ..
# Run in QEMU
make run
make run
```

Run the bounded BIOS/QEMU smoke test with `make smoke-test`; build and test the separate FAT removable-media image with `make uefi-image` and `make uefi-smoke-test`. The UEFI test defaults to `/usr/share/qemu/OVMF.fd` and accepts `OVMF=/path/to/OVMF.fd`. The Makefiles use host GNU tools by default; set `CROSS_COMPILE` or override `CC`, `LD`, and `OBJCOPY` for a cross-toolchain. `BUILD_DIR`, `OS_IMG`, `UEFI_IMG`, `IMAGE_SIZE_SECTORS`, and `QEMU` are configurable. The run target prefers `../qemu/build/qemu-system-x86_64` when present, otherwise it resolves `qemu-system-x86_64` from `PATH`. To see serial output, use `make run-serial`.

User-program sources have a separate build in [`user_prog/`](user_prog/). Building them does not add them to the OS image; end-to-end execution from the shell is not currently verified.

## Documentation

- **[docs/PROJECT_STATUS.md](docs/PROJECT_STATUS.md)** – Full project status and roadmap
- **[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md)** – System architecture diagrams
- **[docs/QUICK_START.md](docs/QUICK_START.md)** – Quick build and test guide
- **[docs/DEBUGGING.md](docs/DEBUGGING.md)** – Debugging guide (GDB, serial, IRQ)
- **[docs/BTRFS_ONDISK_FORMAT.md](docs/BTRFS_ONDISK_FORMAT.md)** – Btrfs on-disk format
- **[docs/USER_MODE_GUIDE.md](docs/USER_MODE_GUIDE.md)** – User mode and demand paging
- **[docs/DRIVER_DEVELOPMENT.md](docs/DRIVER_DEVELOPMENT.md)** – Driver development guide
- **[docs/IMPROVEMENT_PLAN.md](docs/IMPROVEMENT_PLAN.md)** – Detailed improvement roadmap
- **[docs/IMPROVEMENT_PLAN_NO_RETRO.md](docs/IMPROVEMENT_PLAN_NO_RETRO.md)** – Philosophy-aligned roadmap
- **[docs/LONG_TERM_VISION.md](docs/LONG_TERM_VISION.md)** – Long-term vision (3-5 years)
- **[docs/RUST_MIGRATION_PLAN.md](docs/RUST_MIGRATION_PLAN.md)** – C → Rust migration plan
- **[docs/ROADMAP.md](docs/ROADMAP.md)** – milestones toward VM and bare-metal boot
- **[docs/BOOT_CONTRACT.md](docs/BOOT_CONTRACT.md)** – BIOS/UEFI boot contract
- **[docs/DEPLOYMENT.md](docs/DEPLOYMENT.md)** – deployment limitations
- **[docs/IMPLEMENTATION.md](docs/IMPLEMENTATION.md)** – source-tree map and integration status
- **[docs/BTRFS_IMPLEMENTATION.md](docs/BTRFS_IMPLEMENTATION.md)** – Btrfs implementation details
- **[docs/BTRFS_QUICK_REFERENCE.md](docs/BTRFS_QUICK_REFERENCE.md)** – Btrfs quick reference
- **[user_prog/README.md](user_prog/README.md)** – User program examples

## Current limitations

- BIOS and OVMF UEFI boot are VM-tested only; no physical-machine firmware or device compatibility is claimed.
- No physical reference machine has been tested. Generic bare-metal compatibility is not claimed.
- Timer-based preemption is disabled.
- Normal boot does not initialize the block/ATA and VFS stack or mount Btrfs.
- User programs are built separately and are not packaged into the boot image.
- `make iso` and `make bootable` produce artifacts but do not establish supported CD/USB boot paths. See [deployment limitations](docs/DEPLOYMENT.md).
- Btrfs is read-only for root; writes go to `/mem` (memfs overlay) via Phase 1 in-memory CoW.

The intended end goal and acceptance criteria are in the [roadmap](docs/ROADMAP.md).
