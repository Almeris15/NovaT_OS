# Btrfs Filesystem Implementation for NovaT OS

## Overview

This document describes the Btrfs-inspired filesystem implementation for NovaT OS. We implement a simplified, read-only subset of Btrfs focused on: block device abstraction, VFS integration, core metadata structures, path resolution, inode/file reading (inline and regular extents), directory listing, and a minimal API suitable for boot and user-mode program loading.

---

## Architecture Components

### 1. Block Device Layer (`kernel/block.h`, `kernel/block.c`)

**Purpose:** Abstract block device access to support multiple storage devices

**Key Functions:**

- `block_init()` - Initialize block device manager
- `block_register()` - Register a block device (e.g., ATA)
- `block_read()` - Read blocks from device
- `block_write()` - Write blocks to device
- `block_get_size()` - Query device capacity

**Structure:**

```c
typedef struct {
    int (*read)(uint32_t lba, uint16_t count, void* buffer);
    int (*write)(uint32_t lba, uint16_t count, const void* buffer);
    uint64_t (*get_size)(void);
    int (*sync)(void);
} block_ops_t;
```

**Usage Example:**

```c
block_ops_t ata_ops = {
    .read = ata_read_sectors,
    .write = ata_write_sectors,
    .get_size = ata_get_sector_count
};
block_register("ata0", &ata_ops, 512);  // 512-byte sectors
block_read("ata0", 0, 1, buffer);        // Read sector 0
```

### 2. ATA Storage Driver (`kernel/drivers/ata.c`, `kernel/drivers/ata.h`)

**Purpose:** Low-level ATA PIO (Programmed I/O) driver for hard disks/SSDs

**Supported Features:**

- ATA command interface (read/write sectors)
- LBA28 addressing (up to 128GB)
- IDENTIFY command (detect disk parameters)
- Timeout-based operation

**Key Functions:**

- `ata_init()` - Initialize controller, read disk info
- `ata_read_sectors()` - Read sectors via PIO
- `ata_write_sectors()` - Write sectors via PIO
- `ata_get_sector_count()` - Query total sectors

**I/O Ports:**

```bash
0x1F0: Data register (read/write)
0x1F2-0x1F3: Sector count & number
0x1F4-0x1F5: Cylinder low & high
0x1F6: Head/LBA high bits + mode
0x1F7: Status/Command
0x3F6: Control register
```

**PIO Read Process:**

1. Set LBA, sector count, drive
2. Issue READ SECTORS command (0x20)
3. Wait for data ready (DRQ flag)
4. Read 256 words (512 bytes) per sector
5. Repeat for all sectors

**Limitations:**

- PIO mode (not DMA) - slower but simpler
- LBA28 only (128GB max)
- No ATAPI support (CD-ROM, tape)
- Single-threaded (blocking operations)

### 3. Virtual Filesystem Layer (`kernel/fs/vfs.c`, `kernel/fs/vfs.h`)

**Purpose:** Abstract filesystem interface to support multiple FS types

**Key Components:**

- Filesystem registration system
- Path-based file operations
- Stat/metadata queries
- Directory operations

**Operations Structure:**

```c
typedef struct {
    int (*mount)(const char* device);
   int (*unmount)(void);
    int (*open)(const char* path);
    int (*close)(int fd);
    int (*read)(int fd, void* buffer, uint32_t size);
    int (*write)(int fd, const void* buffer, uint32_t size);
    int (*stat)(const char* path, vfs_stat_t* stat);
    int (*readdir)(const char* path);
   int (*mkdir)(const char* path, uint32_t mode);
   int (*rmdir)(const char* path);
   int (*unlink)(const char* path);
} vfs_ops_t;
```

**API Functions:**

- `vfs_init()` - Initialize VFS layer
- `vfs_register()` - Register filesystem driver
- `vfs_mount()` - Mount filesystem on path
- `vfs_open()` / `vfs_close()` - File operations
- `vfs_read()` / `vfs_write()` - Data operations
- `vfs_stat()` - Get file metadata

### 4. Btrfs Filesystem (`kernel/fs/btrfs.c`, `kernel/fs/btrfs.h`)

**Purpose:** Implement core Btrfs structures and operations

**Btrfs Architecture:**

- **Copy-on-Write (COW):** All data writes create new blocks
- **B-trees:** Metadata organized in efficient tree structures
- **Subvolumes:** Snapshots and independent volumes
- **Checksums:** BLAKE2B for data integrity
- **Dynamic Inode Allocation:** No fixed inode table

**Key Structures:**

**Superblock** (at LBA 0):

```c
typedef struct {
    uint8_t checksum[32];         // BLAKE2B hash
    uint8_t fsid[16];             // Unique filesystem ID
    uint64_t generation;          // Transaction counter
    uint64_t root;                // Root tree location
    uint64_t chunk_root;          // Chunk allocation tree
    uint64_t total_bytes;         // Total capacity
    uint64_t bytes_used;          // Used space
    uint32_t nodesize;            // Tree node size (4096)
    uint32_t sectorsize;          // Sector size (4096)
} btrfs_superblock_t;
```

**Inode Item:**

```c
typedef struct {
    uint64_t generation;          // Transaction ID (created)
    uint64_t transid;             // Last modification transaction
    uint64_t size;                // File size in bytes
    uint64_t nbytes;              // Actual allocated (with COW)
    uint32_t nlink;               // Hard link count
    uint32_t uid;                 // User ID
    uint32_t gid;                 // Group ID
    uint32_t mode;                // Permissions + type
    uint64_t flags;               // Inode flags
} btrfs_inode_item_t;
```

**Directory Item:**

```c
typedef struct {
    uint64_t location;            // Key to referenced item
    uint16_t name_len;            // Filename length
    uint8_t type;                 // File type
    char name[];                  // Filename (variable)
} btrfs_dir_item_t;
```

**B-tree Key:**

```c
typedef struct {
    uint64_t objectid;            // Object ID (inode #)
    uint8_t type;                 // Item type (INODE, DIR_ITEM, etc.)
    uint64_t offset;              // Offset or additional data
} btrfs_key_t;
```

**Current Implementation Status:**

| Feature | Status | Notes |
|---------|--------|-------|
| Superblock parsing | ✅ Implemented | Validates signature, reads metadata, caches root bytenr |
| B-tree navigation | ✅ Implemented (basic) | `btrfs_tree_search`, `*_ge`, leaf item access helpers |
| Inode reading | ✅ Implemented | Reads `BTRFS_INODE_ITEM` via tree search |
| Path resolution | ✅ Implemented | `btrfs_resolve_path()` with directory lookups |
| File operations | ✅ Implemented | `btrfs_open/btrfs_read/btrfs_stat/btrfs_close_file/btrfs_seek` |
| Data reading | ✅ Implemented (basic) | Inline extents and single regular extent at/near offset |
| Directory listing | ✅ Implemented | Iterates `BTRFS_DIR_ITEM` entries in leaf |
| Writing | 🚫 Not supported | Read-only subset (use VFS memfs under `/mem` for writes) |
| Checksums/validation | 🟡 Minimal | Magic check only; no BLAKE2B verification yet |

---

## How It All Works Together

### Boot Sequence

```bash
1. Kernel starts
   ↓
2. block_init() - Initialize block device manager
   ↓
3. ata_init() - Initialize ATA controller, detect disk
   ↓
4. vfs_init() - Initialize VFS layer
   ↓
5. btrfs_init() - Initialize Btrfs support
   ↓
6. Register ATA as block device "ata0"
   ↓
7. Register Btrfs as filesystem type
   ↓
8. vfs_mount("/", "btrfs", "ata0")
   - Calls btrfs_mount("ata0")
   - Reads superblock from sector 0
   - Validates Btrfs signature
   - Stores root tree location
   ↓
9. Filesystem ready for operations
```

### File Read Operation

```bash
User calls: vfs_open("/etc/config")
   ↓
VFS looks up "btrfs" filesystem
   ↓
btrfs_open("/etc/config")
   ↓
Search inode tree for path components
   ↓
Find inode for "/etc/config"
   ↓
Return file descriptor
   ↓
User calls: vfs_read(fd, buffer, size)
   ↓
btrfs_read() seeks nearest `EXTENT_DATA` (inline or regular)
   ↓
Reads file data via `block_read(device, ...)` using physical bytenr
   ↓
Returns data to user
```

### Data Flow

```bash
Application (Ring 3)
   ↓
System Call (syscall)
   ↓
VFS Layer (handles paths, permissions)
   ↓
Btrfs Driver (B-tree navigation, allocations)
   ↓
Block Device (abstracts device type)
   ↓
ATA Driver (I/O port access)
   ↓
Disk Hardware (physical storage)
```

---

## Btrfs B-Tree Structure

### Tree Navigation Example

Finding an inode in the Btrfs root tree:

```bash
Root Node (example keys)
├─ Key(objectid=256, type=INODE_ITEM, offset=0) → Inode 256 leaf
├─ Key(objectid=257, type=INODE_ITEM, offset=0) → Inode 257 leaf
├─ Key(objectid=258, type=DIR_ITEM, offset=0)   → Directory items leaf
└─ Key(objectid=259, type=EXTENT_DATA, offset=0) → File extents leaf

Each leaf contains items sorted by key
To find inode 258:
1. Start at root
2. Search for largest key ≤ objectid=258
3. Follow pointer to child node/leaf
4. In leaf, search for exact key
5. Found! Return item data
```

### Sorted Key Order

Keys are sorted by:

1. **objectid** (primary) - Different objects (inodes, dir entries)
2. **type** (secondary) - Item type (INODE_ITEM, DIR_ITEM, etc.)
3. **offset** (tertiary) - For multi-item types (extents, dir entries)

Example order:

```bash
(256, INODE_ITEM, 0)
(256, INODE_REF, 0)
(257, INODE_ITEM, 0)
(257, DIR_ITEM, 0)
(257, DIR_ITEM, 1)
(258, EXTENT_DATA, 0)
(258, EXTENT_DATA, 4096)
(259, ROOT_ITEM, 0)
```

---

## Integration with Kernel

### Includes Required

```c
#include "block.h"           // Block device interface
#include "fs/vfs.h"          // Virtual filesystem
#include "fs/btrfs.h"        // Btrfs driver
#include "drivers/ata.h"     // ATA PIO driver
```

### Initialization Code (in kernel.c)

```c
// Initialize storage subsystems
block_init();
ata_init();
vfs_init();
btrfs_init();

// Register ATA as block device
block_ops_t ata_ops = {
    .read = ata_read_sectors,
    .write = ata_write_sectors,
    .get_size = ata_get_sector_count,
    .sync = NULL
};
block_register("ata0", &ata_ops, 512);

// Register Btrfs as filesystem
vfs_ops_t btrfs_ops = {
    .mount = btrfs_mount,
   .unmount = NULL,
    .open = btrfs_open,
   .close = btrfs_close_file,
    .read = btrfs_read,
   .write = NULL,            // read-only
    .stat = btrfs_stat,
   .readdir = btrfs_readdir,
   .mkdir = NULL,
   .rmdir = NULL,
   .unlink = NULL
};
vfs_register("btrfs", &btrfs_ops);

// Mount filesystem
vfs_mount("/", "btrfs", "ata0");
```

### Build Integration

Add to `scripts/build.ps1`:

```powershell
$blockC = Join-Path $kerDir 'block.c'
$vfsC = Join-Path $kerDir 'fs\vfs.c'
$btrfsC = Join-Path $kerDir 'fs\btrfs.c'
$ataC = Join-Path $kerDir 'drivers\ata.c'

# Compile
x86_64-elf-gcc ... -c $blockC -o $blockObj
x86_64-elf-gcc ... -c $ataC -o $ataObj
x86_64-elf-gcc ... -c $vfsC -o $vfsObj
x86_64-elf-gcc ... -c $btrfsC -o $btrfsObj

# Link
x86_64-elf-ld -n -T $ldScript -o $kerElf ... $blockObj $ataObj $vfsObj $btrfsObj ...
```

---

## Next Steps

### Phase 1: Robust Data Reading (IMMEDIATE)

1. Support reads spanning multiple regular extents
2. Honor holes/sparse regions by returning zeros
3. Add simple read-ahead and bounce buffer reuse

**Files:** `kernel/fs/btrfs.c`

### Phase 2: Validation & Caching

1. Verify superblock and node checksums (BLAKE2B stub)
2. Cache frequently accessed leaves/nodes (LRU)
3. Add basic error checking and bounds validation

**Files:** `kernel/fs/btrfs.c`, `kernel/fs/btrfs_tree.c`

### Phase 3: API polish

1. Add directory readdir pagination and filtering
2. Add lightweight inode cache
3. Provide file seek/size helpers to VFS

### Phase 4: Write Support (Complex - COW)

1. Allocate new blocks
2. Write new data
3. Update metadata trees with COW

### Phase 5: Advanced Features

- Snapshot support
- Subvolume management
- Compression
- Checksums/scrubbing

---

## Performance Considerations

### ATA PIO Limitations

- ~500 KB/s throughput (PIO mode)
- Blocking I/O (CPU busy)
- No interrupt support

### Optimization Opportunities

1. **DMA:** Replace PIO with Direct Memory Access (faster)
2. **IRQ-driven:** Use interrupts instead of polling
3. **Caching:** Cache frequently accessed blocks/inodes
4. **Prefetching:** Read-ahead for sequential access
5. **Async I/O:** Non-blocking operations

### B-Tree Efficiency

- Typical fan-out: 50-100 children per node
- Tree depth for 1TB filesystem: ~3-4 levels
- Search time: O(log N) = typically 2-3 disk reads

---

## Debugging

### Serial Output

All subsystems log to COM1:

```bash
[block] Registered block device: ata0
[ata] Disk: 1000000 sectors (488 MB)
[vfs] Registered filesystem: btrfs
[btrfs] Mounting filesystem
[btrfs] Filesystem mounted successfully
```

### File Read Example

```bash
// From user task
syscall(SYS_OPEN, "/etc/hostname")
→ [vfs] Opening: /etc/hostname
→ [btrfs] Opening file: /etc/hostname

syscall(SYS_READ, fd, buffer, 16)
→ [btrfs] Reading 16 bytes from inode 256
```

---

## References

- [Btrfs Wikipedia](https://en.wikipedia.org/wiki/Btrfs)
- [Btrfs Kernel Docs](https://www.kernel.org/doc/html/latest/filesystems/btrfs.html)
- [ATA/IDE Reference](https://wiki.osdev.org/ATA_PIO_Mode)
- [B-Tree Data Structure](https://en.wikipedia.org/wiki/B-tree)

---

**Status:** Initial architecture and stubs implemented. Ready for B-tree navigation implementation.
