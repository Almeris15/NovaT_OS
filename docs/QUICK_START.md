# Quick Start

## Requirements

- GNU Make
- NASM at `/usr/bin/nasm`
- The x86-64 cross-compiler configured in the root `Makefile`
- QEMU at the configured path or the local `../qemu/build/qemu-system-x86_64`

The cross-compiler path is currently hard-coded; a clean build on a different host may require updating the Makefile configuration.

## Build the kernel image

From the repository root:

```bash
make clean && make
```

This produces `build/os.img`. The root build does not build or package the separate user-program binaries.

## Run the verified QEMU profile

```bash
make run
```

The run target prefers `../qemu/build/qemu-system-x86_64` when present and otherwise uses `/usr/bin/qemu-system-x86_64`. It starts the raw image as an IDE disk using the BIOS boot path. If the selected QEMU has no GTK support, the launcher uses headless mode. The normal boot smoke test reaches the interactive kernel shell; it does not validate all kernel subsystems.

To select a QEMU executable explicitly:

```bash
make run QEMU=/path/to/qemu-system-x86_64
```

For serial output, use `make run-serial`. Review `build/log/serial.log` and `build/log/qemu.log` for the latest run. `make debug` starts the configured debug profile for GDB.

## User-program sources

The separate programs under [`../user_prog/`](../user_prog/) can be compiled with:

```bash
make -C user_prog
```

This creates files under `user_prog/build/`; it does not install them into `build/os.img`. Do not assume shell `exec` examples work until an image-install path and end-to-end user-mode tests exist.

## Known limitations

- This is a BIOS-only verified path; UEFI, ISO, USB, VirtualBox, VMware, and physical-machine boot are not verified.
- Timer IRQ0 remains masked, so timer-driven preemption is unavailable.
- Normal boot does not initialize and mount the storage/VFS stack.
- User-mode, syscall, filesystem, and process features are not covered by the QEMU shell smoke test.

See [Project Status](PROJECT_STATUS.md), [Deployment](DEPLOYMENT.md), and the [Roadmap](ROADMAP.md) for the current boundaries and next steps.
