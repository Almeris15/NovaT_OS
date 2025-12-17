# Btrfs Filesystem - Quick Reference

## Implementation Status

### ✅ Fully Implemented

- **Block Device Layer** - Generic storage interface
- **ATA PIO Driver** - Disk I/O (512-byte sectors, LBA28)
- **Virtual Filesystem** - Mount points and filesystem abstraction
- **Btrfs Read Operations** - Tree navigation, path resolution, multi-extent reads with holes
- **Node Caching** - 8-entry LRU cache for tree nodes
- **Structural Validation** - Bounds checking for leaf items

### 🟡 Partially Implemented

- **Checksum Verification** - Stub only (BLAKE2B not implemented)
- **Directory Operations** - Basic listing (no pagination)
- **VFS Integration** - Read-only with memfs overlay for writes

### ⏳ Not Yet Implemented

- Write operations (COW)
- Snapshots and subvolumes
- Compression support
- Full checksum validation

---

## Architecture

### Storage Stack

```bash
Application → VFS → Btrfs → Block Layer → ATA Driver → Disk
```

### Key Structures

```c
// B-tree key for all metadata
Key = (ObjectID, Type, Offset)

// Common item types:
- INODE_ITEM (1)      // File/directory metadata
- DIR_ITEM (84)       // Directory entries
- EXTENT_DATA (108)   // File data location

// Example tree layout:
(256, INODE_ITEM, 0)      // Root directory inode
(256, DIR_ITEM, ...)      // Directory entries
(257, INODE_ITEM, 0)      // File inode
(257, EXTENT_DATA, 0)     // File data at offset 0
(257, EXTENT_DATA, 4096)  // File data at offset 4096
```

---

## File Locations

```bash
kernel/
├── block.c / block.h              Block device manager
├── drivers/
│   └── ata.c / ata.h              ATA PIO driver
└── fs/
    ├── vfs.c / vfs.h              Virtual filesystem
    ├── btrfs.c / btrfs.h          Btrfs driver
    └── btrfs_tree.c / btrfs_tree.h  B-tree navigation

docs/
├── PROJECT_STATUS.md              Complete project status
└── BTRFS_IMPLEMENTATION.md        Detailed architecture
```

---

## Data Flow Example: Reading a File

### Step 1: Application Issues Read Syscall

```c
fd = syscall(SYS_OPEN, "/home/user/data.txt");
bytes_read = syscall(SYS_READ, fd, buffer, 1024);
```

### Step 2: Syscall Handler Routes to VFS

```bash
Kernel: sys_read(fd, buffer, 1024)
  ↓
VFS: vfs_read(fd, buffer, 1024)
  → Checks which filesystem owns this fd
  ↓
Btrfs: btrfs_read(fd, buffer, 1024)
```

### Step 3: Btrfs Locates File

```bash
Current position in file: offset 0
File descriptor points to inode 1234
  ↓
Query: "What extents store file data starting near current offset?"
  ↓
B-tree search:
  1. Start at root node
  2. Search for key (1234, EXTENT_DATA, 0)
  3. Navigate down tree levels
  4. Find `EXTENT_DATA` item: inline payload or regular extent with physical bytenr
```

### Step 4: Block Device Reads Data

```bash
Btrfs: "Read blocks 512-513 containing file data"
  ↓
Block Device: block_read("ata0", 512, 2, buffer)
  ↓
ATA Driver: Read sectors 512-513 from disk
```

### Step 5: Data Returned to User

```bash
Disk → ATA → Block Layer → Btrfs → VFS → Syscall → User Application
 ↓      ↓         ↓           ↓       ↓       ↓           ↓
Raw   Sectors  Abstracts   Locates Routes  Copies    Receives
sectors        devices     extents  calls   to ring3   data
```

---

## Btrfs Superblock Format

Located at LBA 0 (first 4096 bytes), simplified:

| Offset | Size | Field | Purpose |
|--------|------|-------|---------|
| 0-31 | 32 | checksum | BLAKE2B(0x00 for now) |
| 32-47 | 16 | fsid | Unique filesystem ID |
| 64-71 | 8 | generation | Transaction counter |
| 72-79 | 8 | root_tree_bytenr | Location of root B-tree |
| 80-87 | 8 | chunk_root_bytenr | Location of chunk tree |
| 88-95 | 8 | total_bytes | Total filesystem size |
| 96-103 | 8 | bytes_used | Bytes allocated |
| 104-111 | 8 | root_dir_objectid | Inode # of root dir |
| 112-115 | 4 | sectorsize | Sector size (usually 4096) |
| 116-119 | 4 | nodesize | Tree node size (usually 4096) |
| 120-155 | 36 | sys_chunk_array | Chunk info |

---

## ATA Driver I/O Sequence

### Reading Sector 100

```bash
1. Call: ata_read_sectors(100, 1, buffer)

2. Set up I/O ports:
   Port 0x1F2 ← 1           (read 1 sector)
   Port 0x1F3 ← 100         (LBA bits 0-7)
   Port 0x1F4 ← 0           (LBA bits 8-15)
   Port 0x1F5 ← 0           (LBA bits 16-23)
   Port 0x1F6 ← 0xE0|0      (LBA mode, drive 0, bits 24-27)

3. Issue command:
   Port 0x1F7 ← 0x20        (READ SECTORS)

4. Wait for ready:
   Loop: Read Port 0x1F7
   - If error bit set: return error
   - If DRQ bit set: proceed to read data
   - Otherwise: sleep and retry

5. Read data:
   Loop 256 times:
     word = Read Port 0x1F0  (16-bit word)
     buffer[i++] = word
   (256 words = 512 bytes = 1 sector)

6. Return 1 (success)
```

---

## File Types in Btrfs

| Type | Value | Represents |
|------|-------|-----------|
| FILE | 0x8000 | Regular file |
| DIR | 0x4000 | Directory |
| SYMLINK | 0xA000 | Symbolic link |
| BLOCK | 0x6000 | Block device |
| CHAR | 0x2000 | Character device |
| FIFO | 0x1000 | FIFO/pipe |
| SOCKET | 0xC000 | Unix socket |

---

## Open Questions for Implementation

### B-Tree Traversal

- Improve search to handle multi-leaf ranges and predecessor lookup robustly
- Add LRU cache for leaves; consider prefetch for sequential readdir

### Extent Management

- Reading: handle inline vs regular extents and spanning reads
- Writing: deferred; evaluate minimal writable FS vs extending Btrfs

### Consistency

- Transaction support for COW (future)
- Journal for crash recovery (future)
- Add checksum validation for superblock and nodes (stub initially)

### Performance

- Read-ahead for sequential access (planned)
- LRU cache for inodes/extents (planned)

---

## References

### ATA Specification

- [ATA Command Set](https://en.wikipedia.org/wiki/Parallel_ATA)
- [LBA Addressing](https://en.wikipedia.org/wiki/Logical_block_addressing)
- [PIO Mode](https://wiki.osdev.org/ATA_PIO_Mode)

### Btrfs

- [Btrfs Wiki](https://btrfs.wiki.kernel.org/)
- [Btrfs On-Disk Format](https://btrfs.wiki.kernel.org/index.php/On-disk_Format)
- [B-Tree Data Structure](https://en.wikipedia.org/wiki/B-tree)

### Filesystem Design

- [Typical Filesystem Layout](https://en.wikipedia.org/wiki/File_system)
- [Inode Concept](https://en.wikipedia.org/wiki/Inode)
- [Directory Entry](https://en.wikipedia.org/wiki/Directory_%28computing%29)

---

## Development Roadmap

### Week 1: Core Infrastructure ✅

- Block device abstraction: ✅ Done
- ATA driver: ✅ Done
- VFS framework: ✅ Done
- Btrfs stubs: ✅ Done

### Week 2: B-Tree Navigation (NEXT)

- [ ] Load and cache tree nodes
- [ ] Binary search within nodes
- [ ] Recursive tree traversal
- [ ] Find any key functionality

### Week 3: File Operations

- [ ] Inode reading
- [ ] Directory lookup
- [ ] Path traversal
- [ ] File stat

### Week 4: Data Reading

- [ ] Extent lookup
- [ ] Physical sector calculation
- [ ] File read syscall

### Week 5+: Advanced Features

- [ ] Write/COW support
- [ ] Directory creation
- [ ] File deletion
- [ ] Snapshots

---

**Status:** Foundation layer complete. Ready for B-tree implementation.
