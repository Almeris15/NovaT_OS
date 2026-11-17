# Btrfs Code: Implementation Status

## Status

The repository contains experimental, read-oriented Btrfs parsing code in `kernel/fs/btrfs.c` and `kernel/fs/btrfs_tree.c`. The normal boot path calls `btrfs_init()`, but does not initialize the block/ATA and VFS layers or mount a filesystem. Therefore Btrfs is not currently an accessible mounted filesystem in the booted OS.

The code has not been validated end-to-end against standard Btrfs images. It must not be described as general Btrfs support.

## Known format and validation limitations

- The current mount/parser path assumes a superblock at LBA 0. Standard Btrfs superblocks are located at defined offsets (including the primary superblock at 64 KiB), not at the start of the device.
- Node checksum handling is limited to the implementation's BLAKE2b path; standard Btrfs images commonly use CRC32C and can use other checksum types. Supported checksum types and feature flags are not generally negotiated.
- A superblock checksum mismatch is reported as a warning and parsing continues; this is not a safe integrity policy.
- The node cache is an eight-entry round-robin cache, not an LRU cache.
- The code is read-only and has no transactional write/COW implementation.
- Even if the parser compiles, this does not demonstrate correct handling of real-world chunk mappings, multiple devices, subvolumes, compression, or all extent forms.

These are compatibility and safety blockers, not just missing performance features. Do not use the code to modify important filesystems or disks.

## Related source

- `kernel/block.c` and `kernel/block.h`: block-device abstraction.
- `kernel/drivers/ata.c` and `kernel/drivers/ata.h`: ATA PIO driver code.
- `kernel/fs/vfs.c` and `kernel/fs/vfs.h`: VFS code.
- `kernel/fs/btrfs.c` and `kernel/fs/btrfs.h`: Btrfs parsing and file operations.
- `kernel/fs/btrfs_tree.c` and `kernel/fs/btrfs_tree.h`: tree navigation.

Normal boot does not currently initialize the block/ATA and VFS layers or mount Btrfs, so the data path described in older versions of this document is not active.

## Work required before claiming support

1. Read standard superblock locations and select the newest valid copy.
2. Validate checksum type, checksum, feature flags, node bounds, and all device reads; reject unsupported or corrupt metadata safely.
3. Implement and test chunk mapping and supported on-disk layouts against generated standard Btrfs fixtures.
4. Add unit tests for metadata parsing and integration tests using disposable images.
5. Wire storage, VFS, and mount initialization in dependency order, with failures visible at boot.
6. State the tested Btrfs feature subset precisely. Keep writes disabled unless a separate, crash-safe design is implemented and tested.

See [Project Status](PROJECT_STATUS.md) for what the normal boot currently initializes and [Roadmap](../ROADMAP.md) for broader OS milestones.
