# NovaT_OS

NovaT_OS is an experimental 64-bit x86 operating system. Its custom BIOS and UEFI
loaders reach the kernel shell in separate QEMU profiles. Physical hardware support
has not been verified.

## Current status

- The normal, non-minimal boot initializes the kernel memory manager, VFS, syscall
  interface, block/cache and ATA layers, registers Btrfs, and mounts DevFS at `/dev`
  and MemFS at `/mem`.
- Btrfs is **not mounted as root**. Disk-backed filesystem reads, ATA DMA, and
  physical storage behavior are not established by the release tests.
- IRQ0 is masked during early initialization and unmasked when the scheduler starts.
  Timer-driven scheduling runs in QEMU, but fairness, sleep/wakeup, and general
  kernel-task context switching need further validation.
- `make test` exercises the embedded user-mode hello program, including fork/CoW,
  demand paging, a child-to-parent pipe transfer, and a ring-3 signal handler and
  return.
- xHCI enumerates root-port devices on `q35`, and a boot-protocol USB HID keyboard
  feeds the shared shell input ring. `make usb-test` injects `help` and verifies
  the input end-to-end; report-protocol HID, hubs, and USB mass storage are not
  implemented yet.
- CI runs the build, a pinned-toolchain check, `make test`, `make uefi-smoke-test`,
  `make uefi-map-test`, `make bootloader-test`, `make acpi-test`,
  `make platform-test`, `make interrupt-test`, `make memory-test`,
  `make storage-test`, and `make usb-test`; each run records its tool versions
  and git commit in `build/log/versions.txt`.

See [docs/STATUS_MATRIX.md](docs/STATUS_MATRIX.md) for the verified/unverified
boundary and [docs/ROADMAP.md](docs/ROADMAP.md) for planned work.

## Build and test

### Requirements

- GNU Make
- GCC, binutils (`ld` and `objcopy`)
- NASM
- QEMU x86-64 for run and test targets
- OVMF for `make uefi-smoke-test`

The root Makefile uses host GNU tools by default. `CROSS_COMPILE` and individual
tool variables can override them. The repository's Dockerfile provides a
containerized Linux build environment.

### Native Linux or WSL

On Ubuntu/Debian:

```bash
sudo apt-get update
sudo apt-get install build-essential nasm qemu-system-x86
make clean
make
```

### Docker

Build the image once:

```bash
docker build -t novatos-build .
```

Run these from Linux/WSL:

```bash
docker run --rm -v "$(pwd):/src" novatos-build make smoke-test
docker run --rm -v "$(pwd):/src" novatos-build make test
```

From Windows PowerShell with Docker Desktop, mount the repository using its
PowerShell path:

```powershell
docker run --rm -v "${PWD}:/src" novatos-build make smoke-test
docker run --rm -v "${PWD}:/src" novatos-build make test
```

### Useful Make targets

| Command | Purpose |
| ------- | ------- |
| `make` | Build the BIOS kernel image (`build/os.img`). |
| `make clean && make` | Clean BIOS image build. |
| `make smoke-test` | Clean-build and boot the BIOS image; require `[shell] ready` within 60 seconds. |
| `make test` | Run ring-3 integration assertions for hello, fork/CoW, demand paging, pipes, signals, task exit, shell scheduling, and a packaged `/bin/u0test` launch with argv/env. |
| `make u0-test` | Clean-build and run only the packaged `/bin` launch check (archive registration, argv forwarding, `PATH`/`USER` delivery). |
| `make user` | Build all standalone programs from `user_prog/`; only a curated subset is packaged into the kernel image under `/bin`. |
| `make user_progs` | Build the embedded hello ELF object used by the kernel image. |
| `make bootloader-test` | Test BIOS loader faults: short reads, undersized disks, invalid kernel signatures, malformed E820 maps, missing usable memory, oversized image claims, reserved regions overlapping the kernel, and the 16 MiB low-memory profile. |
| `make uefi-image` | Build the UEFI removable-media image. |
| `make uefi-smoke-test` | Boot that image under OVMF; set `OVMF=/path/to/OVMF.fd` if needed. |
| `make uefi-map-test` | Boot fault-injected UEFI loaders and require the malformed-map and uncovered-kernel rejection messages. |
| `make acpi-test` | Validate ACPI parsing against valid and malformed host fixtures (checksums, lengths, MADT entry bounds, TPM2/HPET). |
| `make platform-test` | Boot on SeaBIOS `pc` and `q35`; require LAPIC/I/O APIC reporting and a complete PCI list including an injected `pci-testdev`. |
| `make usb-test` | Boot `q35` with `qemu-xhci`, a USB HID keyboard, and a USB storage fixture; require enumeration, injected keyboard input reaching the shell, and an untouched fixture. |
| `make toolchain-lock-check` | Fail if the toolchain differs from `toolchain.lock` (run in the pinned container). |
| `make versions` | Record QEMU, OVMF, toolchain, and git provenance in `build/log/versions.txt`. |
| `make run` | Run the BIOS image in the configured QEMU profile. |
| `make run-serial` | Run QEMU with serial logging to `build/log/serial.log`. |
| `make debug` | Start QEMU paused for GDB on port 1234. |

`make smoke-test` is a boot smoke test, not a filesystem or hardware test.
`make test` runs the embedded ring-3 profile and then injects
`exec /bin/u0test alpha beta` through the shell, requiring deterministic
`[U0] PASS` output from the packaged binary. Programs outside the curated
subset (`hello`, `u0test`, `test_mmap`) are built by `make user` but are not
installed into the boot image.

### VirtualBox (experimental BIOS testing)

The supported VirtualBox profile is BIOS only, for VirtualBox **7.2.22 or later**.
VirtualBox 7.2.22+ is the only VM version range covered by this profile; EFI,
older VirtualBox releases, VMware, QEMU, and physical compatibility are separate
concerns. Do not use the ISO target for booting.

On Windows, from PowerShell in the repository root, build and run the known QEMU
BIOS smoke test first. This also produces `build\os.img`:

```powershell
docker run --rm -v "${PWD}:/src" novatos-build make smoke-test
make virtualbox-vm
```

`make virtualbox-vm` verifies the VirtualBox version, converts `build/os.img` to
`build/NovaT_OS-vbox.vdi`, and creates a BIOS/PIIX3 VM named
`NovaT_OS-VirtualBox-BIOS`. It records COM1 output at
`build/log/virtualbox-serial.log`.

Manual configuration equivalent:

1. Create a VM with type **Other/Unknown (64-bit)**, one CPU, and 128 MiB RAM.
2. Choose **Do not add a virtual hard disk** in the creation wizard.
3. In **Settings > System > Motherboard**, leave EFI disabled and put **Hard Disk**
   first in the boot order.
4. In **Settings > Storage**, attach the new VDI as an **existing hard disk** on
   an IDE controller (primary master if available). Do not attach it as an optical
   drive.
5. Start the VM, click inside its window to capture the keyboard, and try `help`.
   Backspace should erase the character before the cursor.

For serial diagnostics, enable COM1 and select **Raw File**, using an absolute
host path for the log file. The shell's `/mem` files are volatile; this test does
not verify persistent disk writes. If the VM fails to boot or accept input, record
the VirtualBox version, firmware setting, storage controller, and serial output.

The profile defaults to ACPI, I/O APIC, and HPET enabled. Legacy PIT and PS/2
keyboard paths remain active as fallbacks. The exact settings are recorded in
`build/log/virtualbox-profile.txt` and the machine-readable configuration in
`build/log/virtualbox-machine.txt`.
Set `VBOX_HOST_CPU` with the physical/host processor name when creating the
evidence profile, for example `VBOX_HOST_CPU="AMD Ryzen 7 7735HS" make virtualbox-vm`.

Run `make virtualbox-test` to start the VM headlessly and require `[shell] ready`
within 60 seconds. Use `VBOX_IOAPIC=off VBOX_HPET=off make virtualbox-vm` to create
a legacy fallback variant. Use `VBOX_ACPI=off` only for a diagnostic isolation run.
Run `make virtualbox-storage-test` for the first ATA PIO/bus-master DMA storage
profile: it rebuilds the storage-self-test kernel and attaches a deterministic
4 MiB IDE fixture as the secondary master.

## Kernel shell

Use `help` for the current built-in command list, including task/job controls,
filesystem commands, `testpipe`, and `testdev`. The existence of a command does not
imply that every backing filesystem or device path is available in normal boot; see
the status matrix.

## User-mode test and syscall ABI

`make test` starts the embedded ELF in ring 3 and checks:

- `sys_write` output and process/task completion
- `fork()` copy-on-write isolation
- on-demand allocation for pages touched in the user stack region
- a child writing a pipe payload that its parent reads and verifies
- self-sent SIGUSR1 delivery to a CPL3 handler and return through `SYS_SIGRETURN`

The intended syscall register convention uses `RAX` for the syscall number and
return value; arguments are supplied in `RDI`, `RSI`, `RDX`, `R10`, `R8`, and `R9`.
The return path is `iretq`. The current assembly-to-C bridge does not correctly
forward syscall arguments 4–6, so only the first three arguments are established by
the integration tests; calls such as `SYS_MMAP` that need later arguments are not
reliable yet. The syscall numbers and implementation details are in
[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) and
`kernel/arch/x86_64/syscall.h`. Defined syscall numbers do not guarantee complete
POSIX or Linux-compatible behavior.

## Source layout

| Path | Contents |
| ---- | -------- |
| `bootloader/` | BIOS and UEFI loaders |
| `kernel/arch/x86_64/` | GDT, IDT, PIC, TSS, syscall entry |
| `kernel/init/` | Kernel boot and scheduler bootstrap |
| `kernel/mm/` | Frame allocation, heap, VMM, CoW |
| `kernel/task/` | Tasks, signals, synchronization, pipes |
| `kernel/fs/` | VFS, DevFS, Btrfs |
| `kernel/drivers/` | ATA, block/cache, console, keyboard, timer, PCI, ACPI, NVMe, xHCI, and USB HID sources |
| `kernel/ipc/` | Capability, endpoint, message, and portal sources; not all are in the default build |
| `kernel/exec/` | ELF loader and user-mode transition helpers |
| `user_prog/` | Separately built user programs and user libc |
| `docs/` | Architecture, status, roadmap, and subsystem guides |

## Limitations

- BIOS and OVMF boot have been tested in QEMU only; no physical machine is verified.
- Btrfs is registered but not mounted as root; disk-backed VFS reads are unverified,
  and writes use an in-memory CoW path that never reaches disk.
- ATA PIO/bus-master DMA on `pc` and AHCI on `q35` are verified against a fixture
  image by `make storage-test`; physical disks, hotplug, and DMA above 4 GiB are
  untested. The xHCI controller is initialized and enumerates root-port devices;
  a boot-protocol HID keyboard is verified by `make usb-test`, but report-protocol
  HID, hubs, USB mass storage, and physical controllers are not implemented yet.
  NVMe is a PCI probe stub.
- Secure Boot is implemented for UEFI: `make secureboot-test` verifies signed kernels,
  rejects invalid signatures, and exercises OVMF firmware-enforced loader enrollment.
  TPM 2.0 and measured boot remain unimplemented.
- IRQ1 is unmasked at scheduler start and `make interrupt-test` verifies injected
  PS/2 input; `make usb-test` verifies injected USB HID boot-protocol input.
  Physical keyboards and non-US layouts are untested.
- User page faults in the lower user address range are broadly demand-mapped; there
  is no complete VMA policy. Invalid user faults terminate the task; kernel faults
  remain fatal.
- Scheduler deadlines, timer preemption, and a 60-second stress profile are verified
  by `make scheduler-test`; physical scheduling and sync-primitive contention remain
  unverified.
- A curated static subset (`hello`, `u0test`, `test_mmap`) is packaged under
  `/bin`; other standalone programs are built separately but not installed.
  Dynamic linking and runtime disk `exec` are not verified.
- `make iso` and `make bootable` are not validated boot paths.

## Documentation

- [Status matrix](docs/STATUS_MATRIX.md)
- [Architecture](docs/ARCHITECTURE.md)
- [Roadmap](docs/ROADMAP.md)
- [Long-term vision](docs/LONG_TERM_VISION.md)
- [Documentation index](docs/README.md)
- [Boot contract](docs/reference/BOOT_CONTRACT.md)
- [User-mode programming](docs/reference/USER_MODE_PROGRAMMING.md)
- [Syscall ABI](docs/reference/SYSCALL_ABI.md)
- [Driver development](docs/reference/DRIVER_DEVELOPMENT.md)
- [Btrfs on-disk format](docs/reference/BTRFS_ONDISK_FORMAT.md)
- [Debugging](docs/reference/DEBUGGING.md)
- [Musl porting](docs/reference/MUSL_PORTING.md)
- [Hardware support matrix](docs/reference/HARDWARE_MATRIX.md)
- [User program README](user_prog/README.md)
