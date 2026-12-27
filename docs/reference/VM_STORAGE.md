# VM Persistent Data Volume (S5 / G12)

**Status:** Implemented and verified by `make vm-storage-test` on QEMU `q35` with
TCG. VM-only; physical media and physical power loss are outside this claim.
F3 (2026-12-23) keeps the raw unpartitioned layout and explicitly scopes out
GPT/partition discovery, mount options, and trim/discard; snapshots and
compression remain deferred.

This document defines the S5 persistent storage layout, the boot and init path,
the on-disk compatibility gate, and the host-managed backup/upgrade/rollback
model. It is not a persistent system-root design and does not claim general
Btrfs write interoperability.

## Scope and non-goals

In scope:

- an optional second raw IDE disk mounted read-write at `/persist`;
- a user-mode init read from `/persist/init` and launched at boot;
- files that survive guest reboot, QEMU cold boot, and a stopped-image copy;
- safe recovery to the normal shell when the volume is missing or rejected;
- documented host-side backup and rollback of the data image;
- F3 scope decision: a raw unpartitioned data disk, read-write mount without
  option parsing, and no trim/discard pass-through, because the VM profile does
  not need them.

Not in scope:

- mounting Btrfs as `/`, or booting the kernel from the persistent volume;
- GPT/partition discovery or a partitioned system-disk layout;
- reading or writing standard `mkfs.btrfs` images with the NovaT allocator;
- mount options, subvolume selection, or trim/discard;
- an in-guest upgrade transaction, snapshots, compression, or a log tree;
- a userland PID 1 or service dependency/restart policy;
- physical-device durability or power-loss testing.

## Disk layout

| Disk | QEMU argument | Contents | Replaceable |
| --- | --- | --- | --- |
| 0 | `-drive if=ide,index=0,...` | Kernel/boot image (BIOS or UEFI) | Yes, independently |
| 1 | `-drive if=ide,index=1,...` | Persistent data volume | Yes, restore from backup |

The data volume is a **raw** device: no partition table is parsed. The kernel
discovers it by block-device name (`ahci1` on the tested `q35` profile, `ata1`
on the ATA path) and mounts it at `/persist`.

The filesystem is NovaT's writable Btrfs extension:

- standard superblock at `0x10000` with BLAKE2b-256 checksums;
- the NovaT `NVTALLOC` allocator state block at `0x230000`
  (`MIXED_CHUNK + 0x30000` in the fixture layout);
- a Btrfs extent tree covering the SYSTEM chunk's live tree blocks and the
  mixed chunk, updated incrementally with path-copy B-tree commits and
  journaled on every committed transaction;
- the NovaT redo journal in the reserved `0x20000..0x100000` area.

A standard Btrfs image without the allocator state block still mounts
read-only through the S0 path, but cannot be used as the S5 data volume.

## Boot and init path

1. The kernel boots from disk 0 as usual.
2. The read-only `/bin` archive is populated in memfs.
3. `persist_mount()` finds the second disk and mounts it read-write at
   `/persist`. On failure it prints a diagnostic and returns to the normal
   shell; booting is never blocked by the optional volume.
4. `persist_prepare_init()` looks for `/persist/init`. On the first boot it
   copies the packaged `/bin/persist_init` ELF to `/persist/init`, then reads
   the file back through the mounted filesystem, validates the ELF header, and
   hands it to `scheduler_bootstrap()`.
5. The scheduler starts the persistent init as a ring-3 task. The kernel shell
   remains a separate task and stays available for recovery and diagnostics.

The init is deliberately small: it proves the boot path reads and executes the
user-mode program from the mounted volume. Additional services are managed by
the kernel-hosted service manager described below.

`/persist/init` is installed once. Replacing the boot image does **not**
overwrite an existing `/persist/init`; the volume's copy is authoritative. To
install a newer packaged init, remove `/persist/init` (or restore a fresh data
image) while the VM is stopped, or delete it through the shell, then boot again.

## Service manager (F2)

The kernel-hosted service manager reads `/persist/services.conf` when the
persistent volume is mounted writable. Each non-empty, non-comment line has the
form:

```text
name /path/to/program [arg ...]
```

Names are up to 31 characters from letters, digits, `-`, `_`, and `.`; at most
four services are configured, with up to four arguments each. Service programs
must be absolute paths. Lines that fail validation are reported on the serial
log and ignored without blocking the shell or other services.

At boot, configured services are started as ring-3 tasks with their stdout and
stderr captured to `/persist/log/<name>.log` (the directory is created on
demand and the log is truncated at each start). The shell manages them with:

```text
service list
service start <name>
service stop <name>
service restart <name>
service log <name>
```

`service list` shows running/stopped state. `service stop` terminates the task
and detaches its log; a later start or restart truncates and reuses the log, so
a stopped service's log reflects its most recent run. `reboot` and `shutdown`
call `service_manager_shutdown()`, which sends `SIGKILL` to each managed service
and detaches its log before the guest reset/power-off path. If `/persist` is
absent, rejected, or read-only, the service manager is inactive and the kernel
recovery shell starts normally without reading or writing the volume.

## On-disk compatibility and versioning

The writable-format compatibility gate is the `NVTALLOC` state block:

- magic `NVTALLOC`;
- `BTRFS_ALLOC_VERSION` (currently `2`);
- a BLAKE2b-256 checksum over the state block;
- cursor, chunk bounds, and free-list validation.

A writable mount is refused when the state block is missing, corrupt, or carries
an unsupported version. The kernel logs the specific version mismatch and enters
the recovery shell. The version is bumped whenever the allocator or journal
layout changes incompatibly.

A version-mismatched volume is treated as foreign media: the kernel does not
install an init or write user data to it. `make vm-storage-test` verifies this by
booting a version-3 fixture while the kernel expects version 2, requiring the
`allocator: unsupported state version 3` diagnostic, and comparing the image
hash before and after.

**Limit:** a committed NovaT journal is replayed during the read-only mount
before the allocator version gate runs. Do not point an older kernel at a
newer-format volume that may contain a committed transaction; take a host-side
backup before replacing the boot image. The test's version fixture has no
committed journal, so it is unchanged.

## Backup, upgrade, and rollback

The supported model is **host-managed replacement**. The boot image and data
image are independent artifacts:

- **Backup:** stop the VM, then copy the data image:
  `cp persist.img persist-YYYYMMDD.img`. Verify the copy with
  `python3 scripts/python/create-btrfs-fixture.py --verify <copy> --verify-variant mutable`
  or by booting it. The gate boots a stopped-image copy and requires the marker
  and `/persist/init` to survive. For diagnosis use the read-only
  `make btrfs-fsck BTRFS_FSCK_IMAGE=<copy>` walk; the conservative
  `make btrfs-repair BTRFS_FSCK_IMAGE=<copy>` mode may repair one structurally
  valid metadata checksum after full-copy verification, refuses everything else
  unchanged, and is not a substitute for a backup.
- **Upgrade:** replace disk 0 with the new boot image and keep the data disk.
  If the new image uses a different allocator version, the data volume must be
  migrated or recreated on the host; there is no in-guest upgrade transaction.
- **Rollback:** restore the saved data-image copy and/or the previous boot
  image. Both operations are file copies made while the VM is stopped.

Because the data disk is a separate raw file, an upgrade or rollback of the boot
image does not rewrite the data image. Conversely, restoring the data image does
not require reinstalling the boot image.

## Recovery behavior

| Condition | Kernel behavior |
| --- | --- |
| No second disk | `no persistent volume (second disk); recovery shell`; normal shell starts |
| Corrupt superblock/metadata/data | Mount rejected; `volume rejected; recovery shell`; media is not written |
| Unsupported allocator version | `allocator: unsupported state version N`; mount rejected; init is not launched |
| Valid volume, missing `/persist/init` | Init installed from `/bin/persist_init`, then loaded and launched |
| Valid volume, valid init | Init loaded from `/persist` and launched in ring 3 |

The test hashes the corrupt-superblock and unsupported-version fixtures before
and after boot to prove rejected media is unchanged.

## Verification

`make vm-storage-test` builds with `VM_STORAGE=1 VM_STORAGE_TEST=1` and uses
disposable images under `build/vm-storage/`:

1. **Boot 1 (q35/AHCI):** mounts `ahci1`, runs the marker write self-test,
   installs `/persist/init` (24 KiB class ELF), loads it back, and requires the
   `[persist-init]` ring-3 marker. Then injects `reboot`.
2. **Guest reboot:** requires the marker read to pass and the init to load and
   run again from the same volume.
3. **Cold boot:** a fresh QEMU process requires the marker and `/persist/init`
   to survive; the host independently verifies the exact `s5note` content and
   its Btrfs checksums.
4. **Backup boot:** copies the stopped data image and requires the marker and
   init to survive from the copy.
5. **No data disk:** requires the missing-volume diagnostic, the shell, and no
   init execution.
6. **Corrupt superblock:** requires rejection, the shell, and an unchanged
   image hash.
7. **Unsupported allocator version:** requires the version diagnostic,
   rejection, the shell, no init execution, and an unchanged image hash.

Logs and provenance are written to `build/vm-storage/log/`.

## Limits

- QEMU/TCG only; the `q35` AHCI profile is covered. The `ata1` path is supported
  by the code but not exercised by this gate.
- Raw second-disk layout is intentional; no GPT or partition discovery, no
  mount-option parsing, and no trim/discard support (explicit F3 non-goals).
- No general Btrfs write interoperability; the NovaT journal is not a Btrfs log
  tree and the allocator state is NovaT-specific. `make btrfs-interop-test`
  checks this boundary, including external `btrfs-progs` behavior when present.
- File writes are capped at 16 MiB (128 KiB per extent, 256 extents per inode).
  Each path-copy commit incrementally updates the Btrfs extent tree and per-chunk
  block-group accounting: the SYSTEM chunk records its static chunk-tree block
  with a `TREE_BLOCK_REF`, and the NovaT allocator's mixed chunk records
  data/tree extents with one ref per extent. Shared refs, clones, snapshots, and
  compression are unsupported/deferred.
- Host-side repair is limited to one structurally valid metadata checksum with
  full-copy verification; it cannot repair bad superblocks, bad data, structural
  tree failures, or multiple damaged metadata blocks.
- The init launch path is a single ELF; extra services are configured through
  `/persist/services.conf` and run by the kernel-hosted service manager. There
  is no userland PID 1, dependency ordering, or automatic restart policy.
- Physical hardware, physical power loss, and `NVTALLOC` migration tooling are
  future work (G15 covers the host-facing install/release workflow).
