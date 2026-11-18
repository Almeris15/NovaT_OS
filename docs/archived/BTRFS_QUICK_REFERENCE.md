# Btrfs Code: Quick Reference

## Current status

Btrfs parser code is present, but the normal boot path does not initialize the block/ATA and VFS layers or mount a filesystem. The parser is experimental and has not been validated against standard Btrfs images. It is not currently usable as the booted OS filesystem.

## Important limitations

- Current parser assumes a superblock at LBA 0; standard Btrfs primary superblock is at 64 KiB.
- Checksum handling is not generally compatible with Btrfs checksum types. Superblock mismatch logs a warning and parsing continues.
- Node caching is eight-entry round-robin, not LRU.
- The code is read-only; there is no transactional write support.
- Real-world feature compatibility, including chunk mappings and checksummed metadata, is not established.

Do not rely on this code to read important data or write to a disk.

## Source map

```text
kernel/block.c, kernel/block.h          Block-device abstraction code
kernel/drivers/ata.c, kernel/drivers/ata.h  ATA PIO driver code
kernel/fs/vfs.c, kernel/fs/vfs.h       VFS code
kernel/fs/btrfs.c, kernel/fs/btrfs.h   Btrfs parser and file-operation code
kernel/fs/btrfs_tree.c, kernel/fs/btrfs_tree.h  Tree-navigation code
```

These are source components, not an active storage stack in the currently verified boot.

## Before expanding filesystem work

Prioritize standard superblock discovery, checksum/feature validation, chunk mapping, malformed-input tests, integration with an initialized block/VFS stack, and disposable-image tests. Keep writes disabled until crash consistency and recovery are designed.

See [Btrfs implementation status](BTRFS_IMPLEMENTATION.md), [Project Status](PROJECT_STATUS.md), and [Roadmap](../ROADMAP.md).
