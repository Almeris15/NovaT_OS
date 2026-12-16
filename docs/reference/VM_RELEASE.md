# VM Release and Recovery Design (P6 / G15)

**Status:** Implemented host-managed baseline; `make vm-release-test` is the
integration gate. Passing status must be based on run evidence for the current
revision. Manifest hashes provide integrity, not publisher authentication.

This document defines the first personal-use VM release as a host-managed,
single-user QEMU guest. It is designed to work with NovaT's current optional
`/persist` data volume and recovery shell. It does not define an in-guest
installer, system-root filesystem, general Btrfs format, or physical-machine
release. The assumed guest boundary is the offline, single-user, trusted-console
model in [SECURITY_MODEL.md](SECURITY_MODEL.md): host/QEMU compromise, console
access, and offline access to the disk images are outside the guest's
protection.

## Selected VM profile and disk layout

The reference release profile is QEMU `q35`, OVMF/UEFI, TCG, 128 MiB RAM, and
two virtual disks. The guest must boot to the shell when disk 1 is absent or
rejected. G15 combines the UEFI and G12 storage paths in one test.

| Device | Release artifact | Format and contents | Guest role |
| --- | --- | --- | --- |
| Disk 0 | `novatos-<version>-uefi.img` | 64 MiB raw, unpartitioned FAT16 removable-media image; `EFI/BOOT/BOOTX64.EFI`, `KERNEL.BIN`, and `KERNEL.SIG` | Replaceable boot/system image |
| Disk 1 | `novatos-<vm-id>-data.raw` | 128 MiB raw, unpartitioned NovaT writable Btrfs extension with `NVTALLOC` version 2 and NovaT journal | Persistent user data mounted at `/persist` |

Disk 0 is produced from the existing `make uefi-image` path. Disk 1 is
independent and must never be recreated over an existing file by the install
workflow. Its `NVTALLOC` allocator and journal extensions are NovaT-specific;
the image is not generally writable by other Btrfs implementations. G15
provides a host-side creator for a new data volume and verifies the chosen
128 MiB geometry.

The host helper is `scripts/python/vm-release.py`. Its `data` command creates a
new 128 MiB mutable NovaT volume and refuses an existing output. `bundle`
creates a versioned bundle from a built UEFI image and embeds source/build
provenance plus the required data format; `verify` checks manifest version,
safe artifact names, byte lengths, and SHA-256 digests. `install` requires a
nonexistent VM directory and copies verified artifacts, the data disk, a fresh
OVMF variable store, and a QEMU configuration. `upgrade` verifies the
candidate and the actual `/persist` allocator marker before atomically
replacing only `boot.img`; it refuses a data-format mismatch. `rollback` checks
the backup release against the current data-format marker and restores the prior
boot image and matching firmware/config state from a verified stopped-VM
backup. `backup` and `restore` include boot image, data disk, OVMF variables,
configuration, and release metadata. The VM configuration records the OVMF
code and variable-template SHA-256 values as well as their paths; backup and
restore preserve those identities. The installed release manifest and checksum
list describe `boot.img`, so they remain verifiable after an upgrade. These
host operations assume QEMU is stopped; they do not lock or detect an
independently running process.

The initial release has no persistent system root: system files and `/bin` are
inside the replaceable boot image, while user-created files live on `/persist`.
The `/persist/init` copy remains authoritative once installed; replacing disk 0
does not silently replace it.

## Version and integrity contract

Each bundle has a semantic release version (`MAJOR.MINOR.PATCH`), source commit,
dirty-state flag, build provenance, and a `manifest.json`. Provenance includes
the toolchain-lock digest and the key/value records from `versions.txt`. The
manifest identifies the supported profile, the required `NVTALLOC` name/version,
and each artifact's exact filename, byte length, SHA-256 digest, and format
version. A `SHA256SUMS` file mirrors artifact digests for standard host
verification. Unknown manifest versions, missing files, length mismatches,
digest mismatches, or unsupported persistent-data formats stop install/upgrade
before the boot image is modified.

SHA-256 detects corruption and incomplete copies; by itself it does not prove
who produced a bundle. The default repository Secure Boot test key is not a
release key and must not be used to make a release-authenticity claim. This
first personal-use path is for locally built artifacts whose owner trusts the
build host. A signed release manifest and its offline key distribution are a
separate decision before distributing third-party release bundles. The detached
kernel signature remains checked by the UEFI loader under the existing T0
contract.

The persistent data disk carries `NVTALLOC` version 2 (the A1 allocator moved
from a single cursor/free-list layout to coalesced `(start, blocks)` free
ranges). Install, upgrade, and
rollback validate the raw disk's allocator magic, version, and BLAKE2b
checksum. Upgrade requires an exact match between the installed volume and the
candidate manifest; unknown, corrupt, or mismatched volumes are rejected before
the boot image is replaced. A release must not claim in-place compatibility
across a `NVTALLOC` version change until a migration tool and rollback behavior
are implemented and tested.

## Install and first boot

Installation is host-managed and non-destructive:

1. Verify the bundle manifest and SHA-256 digests before writing or launching.
2. Create a new, empty VM directory and copy the verified system image,
   manifest, and VM configuration into it.
3. Create the data volume only when the chosen destination does not exist.
   Refuse to overwrite any existing disk, backup, or firmware-variable file;
   require a new explicit destination for a fresh VM.
4. Create a fresh OVMF variable store from the host's matching OVMF template.
   Keep firmware code read-only and use a per-VM writable variable store.
5. Start QEMU with only the two named image files attached; do not use host block
   device passthrough. If the data disk is missing or invalid, boot to the
   recovery shell and leave it untouched.
6. Record the image hashes, release version, VM configuration, QEMU version,
   OVMF code/template identity, and guest data-format version in the VM
   directory's local manifest.

The release image is an offline artifact; networking is optional. The documented
QEMU command must spell out firmware, machine, RAM, disk order, and disk format
so an existing host disk cannot be selected accidentally.

## Upgrade and rollback

Upgrades are host-managed while the guest is fully stopped. There is no
transactional in-guest updater.

1. Verify the candidate bundle before touching the current VM directory.
2. Make a complete stopped-VM backup as described below and verify its
   manifest.
3. Read and checksum the current data-format marker; require an exact match with
   the candidate manifest's supported data format.
4. Replace only disk 0 using a temporary file in the same directory followed by
   an atomic rename. Keep disk 1, the OVMF variable store, and VM configuration.
5. Boot and verify the expected release marker, `/persist` mount, and a known
   user-data marker. If verification fails, stop the guest and restore the
   previous system image and matching firmware/configuration files.

The first G15 release supports rollback only when the old kernel can safely use
the unchanged data-format version. If an upgrade changes the data format, it
must be a separate, explicit migration operation with a pre-migration backup;
ordinary upgrade must refuse it. Restoring a pre-upgrade data backup may discard
data written after that backup, and the recovery instructions must say so.

## Backup and restore

A backup is one stopped-VM directory containing a manifest and copies of all
state needed to recover the same guest:

- the exact boot/system image and its version/digest;
- the complete `/persist` raw data disk;
- the per-VM writable OVMF variable store when it contains enrolled keys or
  other guest-specific firmware state;
- the QEMU VM configuration and a record of the matching OVMF code/template
  identity.

The backup procedure must stop the VM cleanly, copy each listed file, write a
backup manifest with byte lengths and SHA-256 digests, then verify every copy.
It must not copy a running raw disk. Restore verifies all digests first and
restores the set together into a new directory; it never overwrites the active
VM. Boot the restored copy, verify shell readiness and the saved user-data
marker, and only then treat the restore as good. A copy of `/persist` alone is
not a complete VM backup, and a system image alone cannot recover user data.

## G15 implementation and acceptance

`make vm-release-test` uses only disposable files under
`build/vm-release/` and test the same QEMU `q35`/OVMF/TCG profile documented for
personal use. It should:

- create a release bundle plus fresh 128 MiB data disk and boot to the shell;
- prove the initial disk creator refuses an existing destination and does not
  change a sentinel file representing an unrelated host disk;
- reject a missing, truncated, or digest-mismatched bundle before guest launch;
- reject a bundle requiring a different `NVTALLOC` version without changing
  the installed boot image;
- write a marker to `/persist`, stop the VM, upgrade disk 0 to a second test
  version, and verify both shell readiness and marker persistence;
- upgrade to a distinct bootable image, then install a correctly manifested but
  non-bootable candidate, verify it fails to reach the shell, and restore the
  previous system artifact with its firmware/config state;
- create a stopped-VM backup, verify all manifest entries, restore it into a
  separate directory, boot that restored copy, and verify the data marker;
- corrupt one backup member and require restore to fail before modifying the
  active VM or starting QEMU;
- record QEMU, OVMF, source revision/dirty state, artifact hashes, and test logs.

G15's personal-use VM acceptance is implemented and covered by
`make vm-release-test`. The test must not be described as physical disk,
power-loss, online-upgrade, publisher-authenticity, or standard-Btrfs
interoperability evidence.
