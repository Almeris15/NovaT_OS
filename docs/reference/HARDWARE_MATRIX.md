# Hardware Support Matrix

This file records physical-machine evidence. QEMU profiles are documented separately
in [ROADMAP.md](../ROADMAP.md) and [STATUS_MATRIX.md](../STATUS_MATRIX.md).

## Rules

- Add one machine at a time. A machine is listed only after it passes the checklist
  below on a recorded firmware version.
- Boot from removable media in read-only mode. Do not repartition or write internal
  disks during validation.
- Record the exact firmware version/settings, connected devices, and log paths for
  every run.
- Do not infer broad PC compatibility from this matrix. Each row is a specific,
  tested configuration.
- Secure Boot enrollment is permitted only on a machine with a documented recovery
  path. Keep firmware in setup mode until the first successful boot is recorded.

## Physical machines

| ID | Make / model | CPU | RAM | Firmware + version | Secure Boot | Boot medium | Console | Input | Storage | Result | Log path | Notes |
| -- | ------------ | --- | --- | ------------------ | ----------- | ----------- | ------- | ----- | ------- | ------ | -------- | ----- |
| — | No physical machine verified yet | — | — | — | — | — | — | — | — | — | — | — |

## Validation checklist per machine

Record pass/fail and logs for each item:

- [ ] Cold boot from removable media with the signed UEFI image.
- [ ] Console output visible over serial or screen.
- [ ] Keyboard input works (USB HID via xHCI or PS/2).
- [ ] Storage detected (AHCI preferred; ATA/IDE only if the machine provides it).
- [ ] No internal disk is written; verify by inspecting the disk before/after.
- [ ] Warm reboot succeeds.
- [ ] Media removal and reinsertion succeeds.
- [ ] Firmware boot-order changes do not break boot.
- [ ] Secure Boot enrollment and recovery procedure reproduced (if enabled).
- [ ] TPM 2.0 PCR values and event log captured (if a TPM is present).

## QEMU reference profiles

These are test profiles, not physical machines:

| Profile | Firmware | Machine | CPU mode | Storage | Input | Status |
| ------- | -------- | ------- | -------- | ------- | ----- | ------ |
| BIOS baseline | SeaBIOS | `pc` | TCG | IDE raw disk | PS/2 | Tested (`make smoke-test`) |
| UEFI baseline | OVMF | `pc` | TCG | FAT16 removable media | PS/2 | Tested (`make uefi-smoke-test`) |
| `q35` | SeaBIOS | `q35` | TCG | AHCI, xHCI | PS/2, USB HID boot | Tested (`make platform-test`, `make interrupt-test`, `make usb-test`) |
| KVM | SeaBIOS/OVMF | host-dependent | KVM | AHCI | USB HID | Gate implemented; current WSL `/dev/kvm` unusable, no boot claimed |
| `swtpm` | OVMF | `q35` | TCG | AHCI | USB HID | Tested (`make tpm-test`, `make measured-boot-test`) |
| VirtualBox 7.2.22+ BIOS | BIOS | PIIX3/440FX | VirtualBox 7.2.22r175245 | IDE PIIX4 disk | PS/2 | Baseline and PIT/PS/2 fallback boot passed 2026-12-06; see [VM matrix evidence](VM_MATRIX.md) |

## Adding a machine

1. Select the machine and write down the recovery path before changing firmware settings.
2. Build the signed UEFI removable-media image.
3. Run the checklist with serial logging enabled.
4. Add the row above, including failures and limitations.
5. Update [STATUS_MATRIX.md](../STATUS_MATRIX.md) only for behavior the run actually demonstrated.
6. Record the machine in the release notes; do not generalize beyond the row.
