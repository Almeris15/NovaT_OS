# Virtual-machine profile matrix

This matrix records virtual-machine evidence only; it is not evidence for physical
machines. Re-run a profile after changing its firmware, machine type, device
topology, hypervisor version, or host.

## Repeatable commands

Run `make vm-matrix-test` from a Linux/WSL host after building the BIOS and UEFI
images. It runs the TCG, OVMF, swtpm, KVM, and VirtualBox profiles available on
that host, records `PASS`/`FAIL`/`SKIP` per profile, and writes
`build/vm-matrix/log/vm-matrix.txt`. An unavailable accelerator is a skip; set
`KVM_REQUIRE=1` to require usable KVM.

Individual profiles:

| Profile | Command | Expected evidence |
| ------- | ------- | ----------------- |
| SeaBIOS `pc` + `q35`, TCG | `make platform-test` | `[shell] ready`, ACPI and PCI discovery on both machine types |
| OVMF UEFI | `make uefi-smoke-test` | `[shell] ready`, framebuffer console |
| TPM TIS/CRB | `make tpm-test` | No-device boot, then PCR read/extend and GetRandom through both swtpm transports |
| Measured boot | `make measured-boot-test` | OVMF + swtpm event ordering, shell log dump, reproducible PCR 8 |
| KVM | `make kvm-test` | BIOS `pc` and OVMF `q35` shell boots using `-accel kvm -cpu host`; skips when KVM is not usable |
| VirtualBox BIOS | `make virtualbox-test` | VirtualBox 7.2.22+, PIIX3/440FX, 128 MiB, IDE PIIX4, COM1 serial, shell boot |
| VirtualBox PIT/PS/2 fallback | `VBOX_IOAPIC=off VBOX_HPET=off ... make virtualbox-test` | Separate VM/logs; ACPI on, I/O APIC and HPET off, PIT timer and PS/2 keyboard path |
| VirtualBox ATA PIO/DMA (supplemental) | `make virtualbox-storage-test` | Fixture reads/writes through PIO and bus-master DMA; host verifies the resulting image |

VirtualBox is host-run, not a Docker guest profile. On Windows, invoke the helper
from WSL or Git Bash so it can call the host `VBoxManage.exe`. `VBOX_HOST_CPU`,
`VBOX_VM_NAME`, `VBOX_SERIAL_LOG`, `VBOX_PROFILE_LOG`, and `VBOX_MACHINE_LOG`
can be supplied to make each run identifiable and preserve separate evidence.
Raw fixture images are converted to a companion VDI for attachment; the helper
verifies both the guest-written VDI contents and the unchanged source fixture.

The KVM profile first starts a paused test vCPU to distinguish a usable KVM
accelerator from a present-but-unusable `/dev/kvm`. A WSL `/dev/kvm` device alone
does not prove nested virtualization works. A skipped profile is not a pass.

## Host evidence captured 2026-12-06

Host: Windows with WSL2 Ubuntu 26.04, Linux
`6.18.58.1-microsoft-standard-WSL2`, AMD Ryzen 7 5800X 8-Core Processor.
The host build used GCC 15.2.0, GNU binutils 2.46, NASM 3.01, QEMU 10.2.1,
and OVMF SHA-256
`f38fb01792e502f7d9a19e878eb1b388b549011bade19e76b1b1cc48537c945d`.
The aggregate run summary is `build/h2-native/vm-matrix/log/vm-matrix.txt`.

| Profile | Result | Evidence |
| ------- | ------ | -------- |
| QEMU SeaBIOS `pc`/`q35`, TCG | PASS | `make platform-test`, `build/h2-native/log/platform-pc.log`, `platform-q35.log` |
| QEMU OVMF UEFI, TCG | PASS | `make uefi-smoke-test`; standard provenance and serial logs |
| `swtpm` TIS and CRB | PASS | `make tpm-test` in the pinned `novatos-build` container; `build/tpm-test/log/` |
| OVMF + `swtpm` measured boot | PASS | `make measured-boot-test` in the pinned `novatos-build` container; `build/measured-boot-test/log/` |
| QEMU KVM | SKIP | `/dev/kvm` is exposed in WSL but QEMU fails initialization with `failed to initialize kvm: No such device`; no KVM boot is claimed |
| VirtualBox BIOS baseline | PASS | VirtualBox `7.2.22r175245`; `[shell] ready`; ACPI/I/O APIC/HPET on; PIT timer; `build/h2-native/log/virtualbox-profile.txt`, `virtualbox-machine.txt`, and `virtualbox-serial.log` |
| VirtualBox PIT/PS/2 fallback | PASS | Separate PIIX3 VM; ACPI on, I/O APIC and HPET off; `[timer] source=PIT rate=100 Hz`, PIC fallback and `[shell] ready`; `build/h2-native/log/virtualbox-pit-ps2-profile.txt`, `virtualbox-pit-ps2-machine.txt`, and `virtualbox-pit-ps2-serial.log` |
| VirtualBox supplemental storage | FAIL / not verified | ATA devices enumerate, but the self-test stalls immediately after `[storagetest] start`; no storage pass is claimed. Logs: `build/virtualbox-storage/log/virtualbox-profile.txt`, `virtualbox-machine.txt`, and `virtualbox-serial.log` |

The VirtualBox storage attempt exposed that a raw `.img` cannot be attached
directly as a VirtualBox hard disk. The helper now creates a companion VDI and
verifies the copied-back guest image; the current storage-driver stall is still
unresolved and is outside the H2 boot-profile acceptance. The fallback boot
establishes PIT selection and shell readiness, not end-to-end PS/2 key injection.

## G11 lifecycle evidence

`make vm-lifecycle-test` runs QEMU TCG on BIOS `pc` and `q35`. On each, it
injects `reboot`, requires a second `[shell] ready`, then injects `shutdown` and
requires the QEMU process to terminate. It additionally boots with `-vga none`,
with no recognized storage device, and with no TPM, requiring shell readiness
and each absent/fallback diagnostic. The 2026-12-06 run passed on both machine
types; logs and provenance are under `build/h2-g11/vm-lifecycle/log/`.

The shutdown test profile attaches QEMU's `isa-debug-exit` device; the shell
command also writes the QEMU/Bochs shutdown port before the test-only exit.
This intentionally makes host termination deterministic. It is not evidence
for ACPI S5 handling on physical hardware, VirtualBox, or a QEMU profile without
that test device. The reboot command uses the standard 8042 reset request.
