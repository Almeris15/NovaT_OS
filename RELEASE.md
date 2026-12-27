# NovaT_OS Release Guide

**Status:** Phase 0 baseline. The supported artifact is a host-managed, offline,
single-user QEMU guest. A release is only meaningful with run evidence for the
exact revision it was built from; this document does not itself certify a build.

This guide is the operational summary. The design rationale, threat boundary,
and per-command acceptance cases live in
[docs/reference/VM_RELEASE.md](docs/reference/VM_RELEASE.md) and
[docs/reference/SECURITY_MODEL.md](docs/reference/SECURITY_MODEL.md).

## Supported profile

| Item | Value |
| ---- | ----- |
| Firmware | OVMF/UEFI (`q35`), Secure Boot capable |
| Accelerator | TCG (KVM is a host-dependent profile, not a release requirement) |
| RAM | 128 MiB |
| Disk 0 | `novatos-<version>-uefi.img`: 64 MiB raw FAT16 removable-media image with `EFI/BOOT/BOOTX64.EFI`, `KERNEL.BIN`, `KERNEL.SIG` |
| Disk 1 | 128 MiB raw NovaT writable data volume, mounted at `/persist` (`NVTALLOC` version 2) |
| Console | Kernel shell on the framebuffer/serial console |
| Network | Optional G14 e1000 profile; not required for the offline baseline |

The boot image is replaceable; `/persist` carries user data and survives boot-image
upgrades. There is **no persistent system root**: system files and `/bin` live
inside disk 0, and `/persist/init` remains authoritative once installed.

## Build

Build and test in the pinned container (see `toolchain.lock` and the Dockerfile)
so QEMU, OVMF, NASM, and the compiler match the recorded evidence:

```bash
make toolchain-lock-check
make all
make uefi-image
```

`make all` produces the BIOS image; `make uefi-image` produces
`build/os-uefi.img`, the release boot artifact.

## Run every gate

```bash
# Whole matrix, sequential (hours under TCG)
make check

# Subset while iterating
make check CHECK_TARGETS="smoke-test test u0-test vm-release-test"
```

`make check` is the local equivalent of the CI matrix. CI runs the same targets
on every push to `main`/`master`, every pull request, and every `v*` tag. A
release requires a green run of both, with the uploaded `build/log/versions.txt`
and gate logs. A tag push runs the matrix and publishes the artifacts only when
it passes.

## Create a release bundle and data volume

```bash
make uefi-image
python3 scripts/python/vm-release.py bundle \
  --image build/os-uefi.img \
  --version 0.2.0 \
  --output build/release-0.2.0 \
  --provenance-file build/log/versions.txt

python3 scripts/python/vm-release.py data --output build/novat-data.raw
python3 scripts/python/vm-release.py verify build/release-0.2.0
```

The bundle contains the boot image, `manifest.json`, and `SHA256SUMS`. Manifests
record the source commit, dirty state, build provenance, the supported profile,
and the required `NVTALLOC` name/version. SHA-256 detects corruption and partial
copies; it does **not** authenticate the publisher. Do not present it as a
release signature.

The data creator refuses an existing destination and never reformats an
existing volume.

## Install

Installation is host-managed and refuses an existing destination:

```bash
python3 scripts/python/vm-release.py install \
  --bundle build/release-0.2.0 \
  --data build/novat-data.raw \
  --ovmf-code /usr/share/OVMF/OVMF_CODE.fd \
  --ovmf-vars /usr/share/OVMF/OVMF_VARS.fd \
  --destination build/vm-novat
```

The destination receives `boot.img`, `persist.raw`, a per-VM writable
`OVMF_VARS.fd`, `vm.json`, and the release metadata. Boot with QEMU `q35`, OVMF,
TCG, 128 MiB RAM, and only those two disks attached. Never use host block-device
passthrough.

First boot must reach the shell, mount `/persist`, and (after the first G12
install) launch `/persist/init` in ring 3. Write a marker file to `/persist`,
reboot, and confirm it survives before treating the install as good.

## Upgrade and rollback

Stop the guest before every host operation. Upgrades replace only disk 0:

```bash
python3 scripts/python/vm-release.py upgrade \
  --bundle build/release-0.2.1 --vm build/vm-novat
```

Upgrade verifies the candidate manifest, checksums, and the current
`/persist` data-format marker, then atomically replaces `boot.img`. It refuses a
bundle that requires a different `NVTALLOC` version. Boot the VM and re-check
the shell, `/persist`, and the marker. If that fails, roll back:

```bash
python3 scripts/python/vm-release.py rollback \
  --backup build/vm-novat-backup --vm build/vm-novat
```

Rollback uses a verified backup of the previous release and matching firmware
and configuration state. It preserves the current data disk only when the
data-format version matches; otherwise it refuses.

## Backup and restore

A backup is a complete stopped-VM directory: boot image, `/persist` volume,
OVMF variable store, VM configuration, and release metadata.

```bash
python3 scripts/python/vm-release.py backup \
  --vm build/vm-novat --destination build/vm-novat-backup
python3 scripts/python/vm-release.py restore \
  --backup build/vm-novat-backup --destination build/vm-novat-restored
```

Backup and restore verify every manifest entry before touching the destination.
Restore never overwrites the active VM. Boot the restored copy and verify shell
readiness and the saved data marker. A copy of `/persist` alone is not a
complete backup.

## Evidence required for a release

1. `make toolchain-lock-check` and `make all` in the pinned container.
2. `make check` green, or a green CI matrix run for the same commit.
3. `make vm-release-test` green for the bundle/install/upgrade/rollback/
   backup/restore cases.
4. `build/log/versions.txt` recording the commit, dirty state, QEMU/OVMF, apt
   snapshot, and toolchain.
5. The release manifest and `SHA256SUMS` regenerated from that exact build.

## Baseline tag

Phase 0 tags the baseline (`v0.2.0`) only after the matrix is green on `main`.
Until then the correct state is an uncommitted or branch-only baseline; do not
label a tag as verified. The tag must point at the commit whose CI run and
`versions.txt` are archived with the release.

Pushing a `v*` tag starts the same workflow as a `main` push: the `build` job
records provenance, the full `test` matrix must pass, and only then does the
`release` job publish `os.img`, `kernel.elf`, the kernel binaries, and
`versions.txt` for that tag. A red matrix publishes nothing.

## Known limits

- Offline, single-user, trusted-console model (T3): no identity, permissions,
  secret storage, encryption at rest, or protection from the host.
- No publisher signatures on release bundles (G19 is proposed, not scheduled).
- No in-guest updater; upgrades are host-managed while the VM is stopped.
- No persistent system root.
- `NVTALLOC`, the NovaT journal, and NovaT-created images are not generally
  interoperable with other Btrfs implementations; `btrfs check` is not claimed.
  `make btrfs-interop-test` verifies that boundary (including optional external
  `btrfs-progs` behavior) without claiming general Btrfs write compatibility.
  The project's own read-only `make btrfs-fsck BTRFS_FSCK_IMAGE=<image>` walk
  reports extent/allocator disagreement without modifying the image.
  Conservative host-side repair (`make btrfs-repair`/`make btrfs-repair-test`)
  fixes only one structurally valid metadata checksum after full-copy
  verification and refuses unrepairable images unchanged; it is not a substitute
  for a backup. Btrfs/ACPI parser fuzzing and the twelve-scenario
  `make storage-crash-test` gate (including ENOSPC/OOM and multi-chunk
  interruption) are the durability evidence. `make btrfs-bench-test` records TCG
  latency/throughput metrics; its KVM profile was skipped on the development host
  because `/dev/kvm` is inaccessible and remains unverified.
- The `/persist` data volume is intentionally a raw unpartitioned disk; GPT or
  partition discovery, mount options, and trim/discard are explicit F3 non-goals.
- Physical disks, physical power loss, and physical firmware/TPM are unverified.
- Files written through the NovaT path are capped at 16 MiB, with at most 256
  extents per inode; path-copy transactions bound their change/block lists at
  1024 each, and the extent tree covers the SYSTEM chunk's static tree block and
  the NovaT mixed chunk with one ref per extent (snapshots, clones, shared-ref
  semantics, and compression are unsupported/deferred).
