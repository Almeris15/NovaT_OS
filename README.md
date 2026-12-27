# NovaT_OS

NovaT_OS is an experimental 64-bit x86 operating system. Its custom BIOS and UEFI
loaders reach the kernel shell in separate QEMU profiles. Physical hardware support
has not been verified.

## Current status

- The normal, non-minimal boot initializes the kernel memory manager, VFS, syscall
  interface, block/cache and ATA layers, registers Btrfs, and mounts DevFS at `/dev`
  and MemFS at `/mem`.
- Btrfs is **not mounted as root**. `make btrfs-test` mounts a real-format fixture
  read-only at `/disk` and verifies metadata and data checksums,
  `make btrfs-trans-test` exercises the S1 block-level journal across a simulated
  crash, `make btrfs-mutate-test` verifies S2/A2b metadata mutation
  (create/rename/unlink, leaf split/merge) with path-copy B-tree updates across
  remount and cold boot on a disposable image, and `make btrfs-data-test` verifies
  S3 file data writes (write/fsync ordering, crash replay, append, truncate, reboot
  persistence) with independent host-side checksum and extent-tree verification;
  each committed transaction incrementally updates the extent tree and per-chunk
  block-group accounting. `make btrfs-fsck BTRFS_FSCK_IMAGE=<image>` runs the
  same read-only host walk over an existing image and the mutation, data, and
  crash gates reuse it; `make btrfs-repair`/`make btrfs-repair-test` add
  conservative repair of one structurally valid metadata checksum after full-copy
  verification and refuse unrepairable images unchanged. `make btrfs-interop-test`
  checks the documented interoperability boundary (including optional external
  `btrfs-progs` behavior) without claiming general Btrfs write compatibility, and
  `make btrfs-bench-test` records TCG latency/throughput metrics (KVM is probed and
  skipped with the recorded reason when `/dev/kvm` is unavailable). `make
storage-crash-test` adds the S4/G6 durability and error-path matrix over twelve
  scenarios: create/update and reboot persistence, interruption before and after
  the journal commit point, torn-header fallback, unlink/create under ENOSPC,
  truncate under OOM, a three-chunk write interrupted after each chunk, and safe
  rejection of corrupt superblock, data, and metadata blocks. Btrfs and ACPI
  parsers also run deterministic mutation fuzz loops alongside their malformed
  fixtures. `make vm-storage-test` mounts a separate raw data disk at `/persist`,
  installs and launches `/persist/init`, and verifies persistence across guest
  reboot, cold boot, and a backup copy; missing, corrupt, and version-mismatched
  volumes fall back to the shell. Physical storage behavior is not established by
  the release tests.
- IRQ0 is masked during early initialization and unmasked when the scheduler starts.
  `make scheduler-test` verifies deadlines, priority under load, mutex/semaphore
  contention, sleep/wake ordering, storage reads, and a 60 s soak with keyboard
  input and the stall watchdog on `pc` and `q35`; `make concurrency-test` drives
  AHCI/cache/USB-MSC/UDP/ICMP traffic while polling USB HID input and requires
  counters to advance without stalls, watchdog failures, or fixture changes.
  Physical scheduling remains unverified.
- `make test` exercises the embedded user-mode hello program, including fork/CoW,
  demand paging, VMA grow-down, partial `munmap`/`mprotect` split/merge,
  file-backed `MAP_PRIVATE` private copies, a child-to-parent pipe transfer, and a
  ring-3 signal handler and return, plus ring-3 syscall/DevFS validation markers.
  `make memory-test` adds heap accounting/canary and ENOMEM injection at VFS
  open/read, pipe creation, and exec, and verifies the recoverable user
  page-table allocation policy with no frame leaks.
- xHCI enumerates root-port devices on `q35`, including a hub with a keyboard
  behind it. `make usb-test` verifies report-protocol HID input, keyboard and
  storage hotplug, and a BOT/SCSI read/write/verify cycle on the QEMU fixture.
- `make vm-network-test` verifies the QEMU e1000 on `pc` and `q35`, static
  IPv4/IPv6 configuration, IPv4 ARP/ICMP gateway reachability, and a
  host-forwarded UDP echo service. Static IPv6, NDP, ICMPv6, and UDP handling
  are implemented; IPv6 gateway connectivity is not yet asserted by the gate.
  Networking is kernel-only and polled; TCP, DHCP/DHCPv6, DNS, and physical NICs
  are not covered.
- `make u1-test` verifies the U1 ET_DYN path, a `PT_INTERP` executable through
  `/bin/ld.so` with a `DT_NEEDED` shared object, `dlopen`/`dlsym`/`dlclose`,
  and file-backed `MAP_SHARED` aliases and writeback. It covers a minimal
  checked x86-64 RELA subset; static remains the default and release model.
- `make vm-userland-test` builds a static userland profile with `/bin/editor`,
  `/bin/fileutil`, `/bin/fault`, and `/bin/svcdemo`, saves and copies files on a
  disposable `/persist` volume, cold-boots, and verifies the bytes on the host.
  It covers an 8 MiB editor open/resave round trip, multi-stage shell pipelines
  and growable redirection capture, shell scripts/chmod/history/completion, the
  `/persist/services.conf` service manager start/list/log/stop/restart lifecycle
  with per-service log capture, metadata listing, injected device I/O faults, full/read-only
  write rejection, shell recovery after a faulting image, and
  missing/rejected-volume recovery.
- `make vm-release-test` exercises the host-managed P6/G15 workflow: a
  SHA-256-manifested UEFI bundle, fresh 128 MiB data disk, install, upgrade,
  rollback, and complete stopped-VM backup/restore under QEMU q35/OVMF/TCG.
  Hashes are integrity checks only, not release signatures.
- CI runs the build, a pinned-toolchain check, `make test`, `make u0-test`,
  `make uefi-smoke-test`, `make uefi-map-test`, `make bootloader-test`,
  `make acpi-test`, `make platform-test`, `make interrupt-test`, `make memory-test`,
  `make scheduler-test`, `make concurrency-test`, `make storage-test`, `make storage-absent-test`,
  `make btrfs-test`, `make btrfs-trans-test`,
  `make btrfs-mutate-test`, `make btrfs-data-test`, `make btrfs-repair-test`,
  `make btrfs-interop-test`, `make btrfs-bench-test`, `make storage-crash-test`,
  `make tpm-test`, `make measured-boot-test`, `make usb-test`,
  `make vm-lifecycle-test`, `make vm-storage-test`, `make vm-time-test`,
  `make vm-network-test`, `make u1-test`, `make vm-userland-test`,
  `make vm-release-test`, and `make secureboot-test`; each run records its tool
  versions and git commit in `build/log/versions.txt`. `make check` runs the
  same matrix locally.

See [docs/STATUS_MATRIX.md](docs/STATUS_MATRIX.md) for the verified/unverified
boundary, [docs/ROADMAP.md](docs/ROADMAP.md) for planned work, and
[RELEASE.md](RELEASE.md) for the supported release profile and host workflow.

## Build and test

### Requirements

- GNU Make
- GCC, binutils (`ld` and `objcopy`)
- NASM
- QEMU x86-64 for run and test targets
- OVMF for `make uefi-smoke-test`
- `swtpm` for `make tpm-test` (included in the Docker image)

The root Makefile uses host GNU tools by default. `CROSS_COMPILE` and individual
tool variables can override them. The repository's Dockerfile provides a
containerized Linux build environment, and a Linux virtual machine can be used
the same way.

### Native Linux or WSL

On Ubuntu/Debian:

```bash
sudo apt-get update
sudo apt-get install build-essential nasm qemu-system-x86 swtpm
make clean
make
```

### Docker

Build the image once:

```bash
docker build -t novatos-build .
```

Run these from Linux/WSL, passing your UID/GID so the container does not leave
root-owned build files behind:

```bash
docker run --rm -u "$(id -u):$(id -g)" -v "$(pwd):/src" novatos-build make smoke-test
docker run --rm -u "$(id -u):$(id -g)" -v "$(pwd):/src" novatos-build make test
```

From Windows PowerShell with Docker Desktop, mount the repository using its
PowerShell path and take the UID/GID from WSL:

```powershell
docker run --rm -u "$(wsl id -u):$(wsl id -g)" -v "${PWD}:/src" novatos-build make smoke-test
docker run --rm -u "$(wsl id -u):$(wsl id -g)" -v "${PWD}:/src" novatos-build make test
```

Without `--user`, Docker writes `build/` as root and a later WSL `make clean` or
the VirtualBox helper cannot overwrite it.

### Linux virtual machine

Use a Linux guest when the host has neither a native Linux environment nor
WSL/Docker. Any hypervisor works (VirtualBox, VMware, Hyper-V, QEMU); the test
gates run QEMU under TCG, so nested virtualization and `/dev/kvm` are optional.

Create a 64-bit Ubuntu/Debian guest with at least 2 CPUs, 4 GiB RAM, and 20 GiB
of disk, then install the build and test dependencies inside the guest:

```bash
sudo apt-get update
sudo apt-get install -y build-essential nasm qemu-system-x86 qemu-utils \
  ovmf sbsigntool python3-virt-firmware openssl python3 parted dosfstools \
  procps xorriso git
```

Clone or copy the repository into the guest filesystem rather than building
over a shared folder (vboxsf/vmhgfs/9p); shared mounts are slower and can break
file timestamps.

```bash
git clone <repository-url> NovaT_OS
cd NovaT_OS
make clean && make
make smoke-test
```

The smoke, loader, filesystem, and driver gates boot QEMU headlessly
(`-display none`), so the guest does not need a desktop session. `make run` uses
the GTK backend when a display is available and falls back to headless
otherwise, logging to `build/log/serial.log`. Set
`OVMF=/path/to/OVMF.fd` if the firmware is not at the default location.

### Useful Make targets

| Command                     | Purpose                                                                                                                                                                                                                                                                                                                                                                              |
| --------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| `make`                      | Build the BIOS kernel image (`build/os.img`).                                                                                                                                                                                                                                                                                                                                        |
| `make all`                  | Explicit form of the default target; build the BIOS kernel image.                                                                                                                                                                                                                                                                                                                    |
| `make clean && make`        | Clean BIOS image build.                                                                                                                                                                                                                                                                                                                                                              |
| `make rebuild`              | Clean the build directory and rebuild the BIOS image.                                                                                                                                                                                                                                                                                                                                |
| `make smoke-test`           | Clean-build and boot the BIOS image; require `[shell] ready` within 60 seconds.                                                                                                                                                                                                                                                                                                      |
| `make test`                 | Run ring-3 integration assertions for hello, fork/CoW, demand paging, pipes, signals, task exit, shell scheduling, and a packaged `/bin/u0test` launch with argv/env.                                                                                                                                                                                                                |
| `make u0-test`              | Clean-build and run only the packaged `/bin` launch check (archive registration, argv forwarding, `PATH`/`USER` delivery).                                                                                                                                                                                                                                                           |
| `make user`                 | Build all standalone programs from `user_prog/`; only a curated subset is packaged into the kernel image under `/bin`.                                                                                                                                                                                                                                                               |
| `make user_progs`           | Build the embedded hello ELF object used by the kernel image.                                                                                                                                                                                                                                                                                                                        |
| `make bootloader-test`      | Test BIOS loader faults: short reads, undersized disks, invalid kernel signatures, malformed E820 maps, missing usable memory, oversized image claims, reserved regions overlapping the kernel, and the 16 MiB low-memory profile.                                                                                                                                                   |
| `make uefi-image`           | Build the UEFI removable-media image.                                                                                                                                                                                                                                                                                                                                                |
| `make uefi-smoke-test`      | Boot that image under OVMF; set `OVMF=/path/to/OVMF.fd` if needed.                                                                                                                                                                                                                                                                                                                   |
| `make uefi-map-test`        | Boot fault-injected UEFI loaders and require the malformed-map and uncovered-kernel rejection messages.                                                                                                                                                                                                                                                                              |
| `make acpi-test`            | Validate ACPI parsing against valid and malformed host fixtures (checksums, lengths, MADT entry bounds, TPM2/HPET).                                                                                                                                                                                                                                                                  |
| `make platform-test`        | Boot on SeaBIOS `pc` and `q35`; require LAPIC/I/O APIC reporting and a complete PCI list including an injected `pci-testdev`.                                                                                                                                                                                                                                                        |
| `make usb-test`             | Boot `q35` with `qemu-xhci`, a USB HID keyboard, and a USB storage fixture; require enumeration, injected keyboard input reaching the shell, and an untouched fixture.                                                                                                                                                                                                               |
| `make scheduler-test`       | Boot `pc` (PIT) and `q35` (LAPIC) with deadline/picker checks, recursive-mutex/semaphore contention, sleep/wake ordering, priority under load, storage reads, a 60 s soak with monitor-injected keyboard input, and the stall watchdog.                                                                                                                                              |
| `make concurrency-test`     | Boot `q35` with AHCI, xHCI (hub/HID/USB-MSC), and e1000; drive storage, cache, USB-MSC, UDP echo, and ICMP concurrently with shell USB HID polling, host-injected `help` and UDP echo, watchdog progress, counter checks, and unchanged fixtures.                                                                                                                                    |
| `make btrfs-fsck`           | Run the read-only host-side filesystem/checksum/extent-tree and allocator walk against `BTRFS_FSCK_IMAGE=<image>`; reports disagreement and never modifies the image.                                                                                                                                                                                                                |
| `make btrfs-repair`         | Conservatively repair one structurally valid metadata checksum in `BTRFS_FSCK_IMAGE=<image>` after full-copy verification; bad superblocks, bad data, structural failures, and multiple damaged metadata blocks are refused unchanged.                                                                                                                                               |
| `make btrfs-repair-test`    | Exercise the repair gate: single metadata-checksum repair, byte-unchanged refusals (bad data, bad superblock, multiple nodes, structural corruption), mutable-fixture repair, and clean-image stability.                                                                                                                                                                             |
| `make btrfs-interop-test`   | Check the documented interoperability boundary: standard superblock/NovaT-extension fixture assertions, fault-variant rejection, and, when `btrfs-progs` is available, external `dump-super`/`check`/`dump-tree` plus standard `mkfs.btrfs` comparison (skips the external branch when tools are absent).                                                                            |
| `make btrfs-bench-test`     | Run the TCG metadata/commit/write/read/unlink benchmark against a disposable fixture and write metrics to `build/btrfs-bench-test/log/metrics.txt`; probe and run KVM when `/dev/kvm` is usable, otherwise record a documented SKIP (`BTRFS_BENCH_REQUIRE_KVM=1` makes it fatal).                                                                                                    |
| `make storage-crash-test`   | Drive the S4/G6 twelve-scenario durability/error matrix over disposable writable Btrfs fixtures: create/update/reboot persistence, interruptions before and after the journal commit point, torn-header fallback, ENOSPC/OOM paths, a three-chunk write interrupted after each chunk, corrupt superblock/data/tree rejection, and the read-only host walk after each applied commit. |
| `make tpm-test`             | Check non-fatal boot without a TPM, then exercise TIS and CRB TPM 2.0 PCR read/extend and GetRandom against `swtpm`.                                                                                                                                                                                                                                                                 |
| `make kvm-test`             | Probe for usable `/dev/kvm`, then boot BIOS `pc` and OVMF `q35` with `-accel kvm`; unavailable KVM is recorded as a skip (use `KVM_REQUIRE=1` to require it).                                                                                                                                                                                                                        |
| `make vm-matrix-test`       | Run the host-supported H2 VM profiles and write PASS/FAIL/SKIP evidence to `build/vm-matrix/log/vm-matrix.txt`; use Docker for swtpm profiles when host swtpm is absent.                                                                                                                                                                                                             |
| `make vm-lifecycle-test`    | G11 QEMU `pc`/`q35` guest reboot/shutdown and no-storage/no-TPM/no-framebuffer shell fallback checks. Shutdown uses a test-only QEMU `isa-debug-exit` device; not a physical power-off test.                                                                                                                                                                                         |
| `make vm-storage-test`      | G12 VM-only persistent data-volume test: separate raw IDE disk mounted at `/persist`, `/persist/init` install and ring-3 launch, reboot/cold-boot/backup-copy persistence, host content check, and missing/corrupt/version-mismatched recovery. Uses NovaT Btrfs extensions; not general Btrfs write interoperability.                                                               |
| `make vm-userland-test`     | G16/F2 userland test: packaged static editor saves files and round-trips an 8 MiB buffer, fileutil lists/copies/moves/removes/fills, shell pipelines/scripts/services run, device I/O faults are injected, the shell returns after each program (including a faulting image), and bytes survive a cold boot on a disposable writable Btrfs fixture.                                  |
| `make vm-time-test`         | G13 guest clock test: RTC-anchored UTC wall clock, monotonic advance after scheduler start, shell `date` and ring-3 `/bin/timecheck` on `pc` and `q35`, plus an invalid-RTC image that boots with the wall clock disabled.                                                                                                                                                           |
| `make toolchain-lock-check` | Fail if the toolchain differs from `toolchain.lock` (run in the pinned container).                                                                                                                                                                                                                                                                                                   |
| `make versions`             | Record QEMU, OVMF, toolchain, and git provenance in `build/log/versions.txt`.                                                                                                                                                                                                                                                                                                        |
| `make iso`                  | Package the kernel and bootloader into `build/NovaT_OS.iso`; data-only, not a bootable path.                                                                                                                                                                                                                                                                                         |
| `make virtualbox-vm`        | Convert `build/os.img` to `build/NovaT_OS-vbox.vdi` and create the VirtualBox BIOS VM (7.2.22+; run on the host, not in Docker).                                                                                                                                                                                                                                                     |
| `make virtualbox-test`      | Start that VM headlessly and require `[shell] ready`; captures profile, machine-readable settings and COM1 output (host only).                                                                                                                                                                                                                                                       |
| `make run`                  | Run the BIOS image in the configured QEMU profile.                                                                                                                                                                                                                                                                                                                                   |
| `make run-serial`           | Run QEMU with serial logging to `build/log/serial.log`.                                                                                                                                                                                                                                                                                                                              |
| `make debug`                | Start QEMU paused for GDB on port 1234.                                                                                                                                                                                                                                                                                                                                              |

`make smoke-test` is a boot smoke test, not a filesystem or hardware test.
`make test` runs the embedded ring-3 profile and then injects
`exec /bin/u0test alpha beta` through the shell, requiring deterministic
`[U0] PASS` output from the packaged binary. Programs outside the curated
subset (`hello`, `u0test`, `test_mmap`) are built by `make user` but are not
installed into the boot image.

### VM matrix (H2)

`make vm-matrix-test` runs the QEMU TCG, OVMF, `swtpm`, KVM, and VirtualBox
profiles supported by the current host. KVM is only reported as passed after
QEMU initializes the accelerator and the guest reaches `[shell] ready`; an
exposed but unusable `/dev/kvm` is recorded as a skip. The swtpm rows reuse
`make tpm-test` and `make measured-boot-test`; Docker is used when the host does
not have `swtpm` installed. VirtualBox runs on the host via `VBoxManage`, not
inside Docker.

See [`docs/reference/VM_MATRIX.md`](docs/reference/VM_MATRIX.md) for profile
commands and VirtualBox 7.2.22+ evidence captured on 2026-12-06. The
supplemental VirtualBox storage fixture currently does not pass and is not
claimed as verified.

### VirtualBox (experimental BIOS testing)

The supported VirtualBox profile is BIOS only, for VirtualBox **7.2.22 or later**.
VirtualBox 7.2.22+ is the only VM version range covered by this profile; EFI,
older VirtualBox releases, VMware, QEMU, and physical compatibility are separate
concerns. Do not use the ISO target for booting.

The VirtualBox targets run on the **host**, because they call the host's
`VBoxManage`. Do not pass them to `docker run`; the container only builds
`build/os.img`. Build in the container or on the host, then run the helper from
WSL or Git Bash.

On Windows, run these from PowerShell in the repository root to build
`build\os.img` and then create the VDI and VM through WSL. `make` is not a
Windows command, so `make virtualbox-vm` fails in PowerShell; run the helper
script directly instead:

```powershell
docker run --rm -u "$(wsl id -u):$(wsl id -g)" -v "${PWD}:/src" novatos-build make all
wsl bash scripts/shell/virtualbox-profile.sh
```

Git Bash works too: run `bash scripts/shell/virtualbox-profile.sh`. The helper
finds `VBoxManage.exe` in the default `C:\Program Files\Oracle\VirtualBox`
location and converts the POSIX paths for the Windows binary. For a clean
rebuild, pass `make rebuild` to the container; Windows PowerShell 5.1 does not
accept `&&`.

If `build/` was created by an earlier Docker run without `--user`, it is owned by
root inside WSL. Remove it once (`wsl -u root rm -rf build`) and rebuild with
`--user`, or run the helper as root: `wsl -u root bash
scripts/shell/virtualbox-profile.sh`.

`make virtualbox-vm` verifies the VirtualBox version, converts `build/os.img` to
`build/NovaT_OS-vbox.vdi`, and creates a BIOS/PIIX3 VM named
`NovaT_OS-VirtualBox-BIOS`. It records COM1 output at
`build/log/virtualbox-serial.log`.

#### VirtualBox disk image (VDI)

The VDI is the supported VirtualBox medium. Build the raw BIOS image first, then
convert and register it:

```bash
make all
# Run on the host (WSL/Git Bash), not through docker run:
make virtualbox-vm
```

| Artifact        | Path                       |
| --------------- | -------------------------- |
| Raw BIOS image  | `build/os.img`             |
| VirtualBox disk | `build/NovaT_OS-vbox.vdi`  |
| VM definition   | `NovaT_OS-VirtualBox-BIOS` |

`make virtualbox-vm` requires VirtualBox 7.2.22 or later and `VBoxManage`;
the helper looks on `PATH` and in the default Windows install location. It
reuses an existing VDI, so delete `build/NovaT_OS-vbox.vdi` before re-running
to capture a new build. A clean rebuild also removes `build/`; just re-run the
helper afterwards, because it recreates the VDI with the UUID the existing VM
already references and reattaches it. To convert without creating a VM:

```bash
VBoxManage convertfromraw build/os.img build/NovaT_OS-vbox.vdi --format VDI
```

Attach the VDI as an IDE hard disk (primary master), never as an optical drive.

#### ISO image

`make iso` packages the kernel and bootloader into `build/NovaT_OS.iso`:

```bash
sudo apt-get install genisoimage
make iso
```

The ISO is **not a bootable or verified path**. NovaT_OS boots through its own
BIOS/UEFI loaders rather than a GRUB/multiboot loader, so `make iso` produces a
data-only image that VirtualBox and physical firmware cannot boot. Use the VDI
above for VirtualBox; `make test-iso`, `make bootable`, and `make iso` are
diagnostic packaging targets only.

Manual configuration equivalent:

1. Create a VM with type **Other/Unknown (64-bit)**, one CPU, and 128 MiB RAM.
2. Choose **Do not add a virtual hard disk** in the creation wizard.
3. In **Settings > System > Motherboard**, leave EFI disabled and put **Hard Disk**
   first in the boot order.
4. In **Settings > Storage**, attach the new VDI as an **existing hard disk** on
   an IDE controller (primary master if available). Do not attach it as an optical
   drive.
5. Start the VM, click inside its window to capture the keyboard, and try `help`.
   Backspace should erase the character before the cursor. If the host uses an
   AZERTY keyboard, run `keymap fr` first; `keymap us` switches back.

For serial diagnostics, enable COM1 and select **Raw File**, using an absolute
host path for the log file. The shell's `/mem` files are volatile; this test does
not verify persistent disk writes. If the VM fails to boot or accept input, record
the VirtualBox version, firmware setting, storage controller, and serial output.

The profile defaults to ACPI, I/O APIC, and HPET enabled. Legacy PIT and PS/2
keyboard paths remain active as fallbacks. The exact settings are recorded in
`build/log/virtualbox-profile.txt` and the machine-readable configuration in
`build/log/virtualbox-machine.txt`.
The helper detects the host CPU from `/proc/cpuinfo` when available. Set
`VBOX_HOST_CPU` to override it.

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

| Path                  | Contents                                                                                      |
| --------------------- | --------------------------------------------------------------------------------------------- |
| `bootloader/`         | BIOS and UEFI loaders                                                                         |
| `kernel/arch/x86_64/` | GDT, IDT, PIC, TSS, syscall entry                                                             |
| `kernel/init/`        | Kernel boot and scheduler bootstrap                                                           |
| `kernel/mm/`          | Frame allocation, heap, VMM, CoW                                                              |
| `kernel/task/`        | Tasks, signals, synchronization, pipes                                                        |
| `kernel/fs/`          | VFS, DevFS, Btrfs                                                                             |
| `kernel/drivers/`     | ATA, block/cache, console, keyboard/keymap, timer, PCI, ACPI, NVMe, xHCI, and USB HID sources |
| `kernel/ipc/`         | Capability, endpoint, message, and portal sources; not all are in the default build           |
| `kernel/exec/`        | ELF loader and user-mode transition helpers                                                   |
| `user_prog/`          | Separately built user programs and user libc                                                  |
| `docs/`               | Architecture, status, roadmap, and subsystem guides                                           |

## Limitations

- BIOS and OVMF boot have been tested in QEMU only; no physical machine is verified.
- Btrfs is registered but not mounted as root; `make btrfs-test` mounts a real-format
  fixture read-only at `/disk` and verifies metadata and data checksums.
  `make btrfs-trans-test` covers the S1 block-level redo journal (commit, crash
  replay, abort, torn header), `make btrfs-mutate-test` covers S2/A2b metadata
  mutation with path-copy B-tree updates, and `make btrfs-data-test` covers S3
  file data writes (write/fsync, chunked crash replay, append, truncate, offset
  overwrite, 1 MiB, 8 MiB, and persistent 12 MiB files, unlink, reboot
  persistence) on a disposable writable image. Each commit incrementally updates
  the extent tree rather than rebuilding whole trees.
  `make storage-crash-test` adds the S4/G6 twelve-scenario durability/error
  matrix: create, update, and reboot persistence; interruption before and after
  the journal COMMITTED header; torn-header fallback; unlink/create under ENOSPC;
  truncate under OOM; a three-chunk write interrupted after chunk 1, 2, or 3; and
  safe rejection of corrupt superblock, data, and metadata blocks.
  `make btrfs-fsck BTRFS_FSCK_IMAGE=<image>` exposes the read-only host walk;
  `make btrfs-repair`/`make btrfs-repair-test` add conservative repair of one
  structurally valid metadata checksum after full-copy verification and refuse
  everything else unchanged. `make btrfs-interop-test` verifies the documented
  boundary, including optional external `btrfs-progs` behavior; general Btrfs
  write interoperability is not claimed. `make btrfs-bench-test` records a TCG
  latency/throughput baseline (KVM skipped on the development host because
  `/dev/kvm` is inaccessible, and no tuning change was made from TCG-only data).
  Extents are capped at 128 KiB (at most 256 per inode) and files at 16 MiB; the
  extent tree covers the SYSTEM chunk's static tree block and the `NVTALLOC`
  mixed chunk with one ref per extent (no snapshots, clones, or shared-ref
  semantics; snapshots and compression are deferred), and the journal is not a
  Btrfs log tree. Physical power loss remains unverified.
- The S5/G12 persistent data volume is a second raw IDE disk mounted at
  `/persist` (`make vm-storage-test`). It installs and launches `/persist/init`,
  rejects missing, corrupt, and allocator-version-mismatched volumes, and uses a
  host-managed backup/replacement model. A kernel-hosted service manager reads
  `/persist/services.conf` and exposes shell `service list/start/stop/restart/log`
  with `/persist/log/<name>.log` capture and a shutdown hook on reboot/shutdown.
  It is not a
  persistent system root; the raw unpartitioned layout is intentional and
  GPT/partition discovery, mount options, and trim/discard are explicit F3
  non-goals. There is no userland PID 1, and it does not claim general Btrfs write
  interoperability. See [docs/reference/VM_STORAGE.md](docs/reference/VM_STORAGE.md).
- The guest clock (`make vm-time-test`) anchors the wall clock once from the CMOS
  RTC in UTC and advances it with the 100 Hz tick; monotonic time always works,
  and `CLOCK_REALTIME` fails when no valid RTC is available. There is no NTP,
  timezone database, paravirtual clock, or RTC write path, the clock can drift
  from the host over long runs, and physical-machine RTC behavior is untested.
  See [docs/reference/TIME.md](docs/reference/TIME.md).
- ATA PIO/bus-master DMA on `pc` and AHCI on `q35` are verified against a fixture
  image by `make storage-test`; physical disks, ATA/AHCI hotplug, and DMA above
  4 GiB are untested. The xHCI controller enumerates root-port devices, a hub and
  its child keyboard, and a USB mass-storage device; `make usb-test` verifies
  report-protocol HID input, BOT/SCSI I/O, and hotplug on `q35`. Physical USB
  controllers and non-`q35` host controllers are untested. NVMe is a PCI probe stub.
- Secure Boot is implemented for UEFI: `make secureboot-test` verifies signed kernels,
  rejects invalid signatures, and exercises OVMF firmware-enforced loader enrollment.
  TPM 2.0 TIS/CRB command support is exercised with `swtpm` by `make tpm-test`;
  measured boot remains unimplemented and physical TPM firmware is unverified.
- IRQ1 is unmasked at scheduler start and `make interrupt-test` verifies injected
  PS/2 input; `make usb-test` verifies injected USB HID report-protocol input. Both
  gates switch to AZERTY and back with the shell's `keymap` command. Physical
  keyboards are untested; only US QWERTY and French AZERTY are implemented.
- Invalid user faults terminate the task and kernel faults remain fatal. Each
  task carries a fixed 32-region VMA table with grow-down mappings, partial
  `munmap`/`mprotect` split/merge, and file-backed `MAP_PRIVATE` private copies;
  the table limit is a constraint.
- Scheduler deadlines, timer preemption, contention, priority under load, and a
  60-second soak with keyboard input and storage reads are verified by
  `make scheduler-test`; `make concurrency-test` drives concurrent storage,
  cache, USB-MSC, network, and USB HID keyboard activity with the watchdog
  armed. Physical scheduling and hardware timing remain unverified.
- The normal boot archive packages `hello`, `u0test`, `test_mmap`,
  `persist_init`, and `timecheck`; test profiles trim the archive to only the
  programs they need so the BIOS loader stays under its 512 KiB staging limit.
- A curated subset (`hello`, `u0test`, `test_mmap`, `persist_init`, `timecheck`)
  is packaged under `/bin`; other standalone programs are built separately but
  not installed. Dynamic linking and disk `exec` are covered on the packaged U1
  profile (`make u1-test`), but general glibc compatibility is not claimed.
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
- [VM security model](docs/reference/SECURITY_MODEL.md)
- [Driver development](docs/reference/DRIVER_DEVELOPMENT.md)
- [Btrfs on-disk format](docs/reference/BTRFS_ONDISK_FORMAT.md)
- [VM persistent data volume](docs/reference/VM_STORAGE.md)
- [Guest clock and time](docs/reference/TIME.md)
- [Debugging](docs/reference/DEBUGGING.md)
- [Musl porting](docs/reference/MUSL_PORTING.md)
- [Hardware support matrix](docs/reference/HARDWARE_MATRIX.md)
- [User program README](user_prog/README.md)
