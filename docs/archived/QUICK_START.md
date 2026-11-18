# Quick Start

## Requirements

- GNU Make
- NASM
- GNU compiler/binutils capable of producing freestanding x86-64 binaries
- Python 3 (for the UEFI FAT image builder)
- QEMU system x86-64 (the local `../qemu/build/qemu-system-x86_64` is preferred when present)
- OVMF firmware for UEFI tests (default: `/usr/share/qemu/OVMF.fd`)

The Makefiles use the host `gcc`, `ld`, `objcopy`, and `nasm` by default. Override individual tool variables (for example `make CC=x86_64-elf-gcc LD=x86_64-elf-ld`) or set `CROSS_COMPILE=x86_64-elf-`. The same `CROSS_COMPILE` setting is supported by `user_prog/Makefile`.

## Build the kernel image

From the repository root:

```bash
make clean && make
```

This produces `build/os.img`. The root build does not build or package the separate user-program binaries.

To run the bounded clean-build smoke test:

```bash
make smoke-test
```

This rebuilds the kernel image from a clean build directory, starts QEMU headlessly with the BIOS `pc` machine, TCG, `qemu64`, 128 MiB of RAM, and an IDE raw disk, then waits up to 60 seconds for the serial marker `[shell] ready`. It fails on timeout, early QEMU exit, or a detected panic/fatal exception, prints diagnostic logs, and terminates the emulator on every exit path. Logs are written to `build/log/serial.log` and `build/log/qemu-smoke.log`.

Build paths, disk size, and tools can be overridden without editing the Makefile:

```bash
make smoke-test BUILD_DIR=out OS_IMG=out/os.img IMAGE_SIZE_SECTORS=2880 \
  CROSS_COMPILE=x86_64-elf- QEMU=/path/to/qemu-system-x86_64
```

`IMAGE_SIZE_SECTORS` defaults to 2880 (1.44 MiB); the build rejects an image too small for the kernel.

The BIOS loader's malformed/short-disk rejection paths can be tested after a build:

```bash
make bootloader-test
```

The smoke-test memory size is configurable in QEMU; the boot contract has been exercised at 32 MiB, 64 MiB, and 128 MiB. A 16 MiB VM currently reaches scheduler startup but not the shell, so 32 MiB is the minimum tested configuration:

```bash
make smoke-test SMOKE_MEMORY=32M
```

See the [BIOS boot contract](../reference/BOOT_CONTRACT.md) for entry registers, image placement, E820 handling, and allocator reservations.

## Build and test the UEFI removable-media image

The UEFI image is a separate FAT16 USB-style disk with
`EFI/BOOT/BOOTX64.EFI` and `kernel.bin`; it does not replace the BIOS image.
The loader uses OVMF boot services, validates the kernel, normalizes the memory
map, and exits boot services before entering the same kernel:

```bash
make uefi-image
make uefi-smoke-test
```

The smoke test runs the image with QEMU TCG, OVMF, `qemu64`, and 128 MiB of
RAM, then waits up to 60 seconds for firmware-map validation and
`[shell] ready`. Override the firmware path with `OVMF=/path/to/OVMF.fd`. Use
a separate output directory when building or testing profiles concurrently:

```bash
make BUILD_DIR=out/uefi uefi-smoke-test OVMF=/path/to/OVMF.fd
```

To exercise the stale-map-key retry path, use a separate build directory with
`UEFI_TEST_STALE_KEY=1`; the test loader intentionally passes a modified first
key and must still reach the shell:

```bash
make BUILD_DIR=out/uefi-retry UEFI_TEST_STALE_KEY=1 uefi-smoke-test
```

This OVMF profile has Secure Boot disabled and is VM-only; it does not establish
USB compatibility on physical hardware. See the [shared BIOS/UEFI boot
contract](../reference/BOOT_CONTRACT.md) for the handoff and normalized memory-map rules.

## Run the verified QEMU profile

```bash
make run
```

The run target prefers `../qemu/build/qemu-system-x86_64` when present and otherwise resolves `qemu-system-x86_64` from `PATH`. It starts the raw image as an IDE disk using the BIOS boot path. If the selected QEMU has no GTK support, the launcher uses headless mode. The smoke test confirms shell startup only; it does not validate all kernel subsystems.

To select a QEMU executable explicitly:

```bash
make run QEMU=/path/to/qemu-system-x86_64
```

For serial output, use `make run-serial`. Review `build/log/serial.log` and `build/log/qemu.log` for the latest run. `make debug` starts the configured debug profile for GDB. When using a custom `BUILD_DIR`, logs and images are placed there.

## User-program sources

The separate programs under [`../user_prog/`](../user_prog/) can be compiled with:

```bash
make -C user_prog
```

This creates files under `user_prog/build/`; it does not install them into `build/os.img`. Do not assume shell `exec` examples work until an image-install path and end-to-end user-mode tests exist.

## Known limitations

- BIOS and OVMF UEFI boot are verified in QEMU only. ISO, physical USB, VirtualBox, VMware, Secure Boot, and physical-machine boot are not verified.
- Timer IRQ0 remains masked, so timer-driven preemption is unavailable.
- Normal boot does not initialize and mount the storage/VFS stack.
- User-mode, syscall, filesystem, and process features are not covered by the QEMU shell smoke test.

See [Project Status](PROJECT_STATUS.md), [Deployment](DEPLOYMENT.md), and the [Roadmap](../ROADMAP.md) for the current boundaries and next steps.
