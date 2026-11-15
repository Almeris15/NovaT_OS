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
| `make test` | Run ring-3 integration assertions for hello, fork/CoW, demand paging, pipes, signals, task exit, and shell scheduling. |
| `make user` | Build standalone programs from `user_prog/`; does not package them into the OS image. |
| `make user_progs` | Build the embedded hello ELF object used by the kernel image. |
| `make bootloader-test` | Test BIOS loader short reads, undersized disks, and invalid kernel signatures. |
| `make uefi-image` | Build the UEFI removable-media image. |
| `make uefi-smoke-test` | Boot that image under OVMF; set `OVMF=/path/to/OVMF.fd` if needed. |
| `make run` | Run the BIOS image in the configured QEMU profile. |
| `make run-serial` | Run QEMU with serial logging to `build/log/serial.log`. |
| `make debug` | Start QEMU paused for GDB on port 1234. |

`make smoke-test` is a boot smoke test, not a filesystem or hardware test.
`make test` uses the embedded hello executable; it does not prove that standalone
programs can be launched from disk. The user programs have a separate Makefile and
are not installed into the boot image.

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
| `kernel/drivers/` | ATA, block/cache, console, keyboard, timer, PCI, ACPI, NVMe sources |
| `kernel/ipc/` | Capability, endpoint, message, and portal sources; not all are in the default build |
| `kernel/exec/` | ELF loader and user-mode transition helpers |
| `user_prog/` | Separately built user programs and user libc |
| `docs/` | Architecture, status, roadmap, and subsystem guides |

## Limitations

- BIOS and OVMF boot have been tested in QEMU only; no physical machine is verified.
- Btrfs is registered but not mounted as root; disk-backed VFS reads are unverified.
- ATA is initialized and registered, but storage I/O and DMA are unverified.
- IRQ1 is masked in normal boot, so keyboard input is not verified.
- User page faults in the lower user address range are broadly demand-mapped; there
  is no complete VMA policy. Invalid user faults terminate the task; kernel faults
  remain fatal.
- `task_sleep_ms()` currently ignores its duration and does not arrange a timer wake.
- Standalone user programs are not packaged into the image; dynamic linking and
  runtime disk `exec` are not verified.
- `make iso` and `make bootable` are not validated boot paths.

## Documentation

- [Status matrix](docs/STATUS_MATRIX.md)
- [Architecture](docs/ARCHITECTURE.md)
- [Roadmap](docs/ROADMAP.md)
- [Long-term vision](docs/LONG_TERM_VISION.md)
- [Boot contract](docs/reference/BOOT_CONTRACT.md)
- [User-mode programming](docs/reference/USER_MODE_PROGRAMMING.md)
- [Driver development](docs/reference/DRIVER_DEVELOPMENT.md)
- [Btrfs on-disk format](docs/reference/BTRFS_ONDISK_FORMAT.md)
- [Debugging](docs/reference/DEBUGGING.md)
- [Musl porting](docs/reference/MUSL_PORTING.md)
- [User program README](user_prog/README.md)
