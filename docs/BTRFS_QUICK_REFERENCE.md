# Btrfs Filesystem - Quick Reference

## What We've Implemented

### ✅ Core Architecture
- **Block Device Layer** - Generic interface for storage devices
- **ATA PIO Driver** - Low-level disk I/O (512-byte sectors)
- **Virtual Filesystem** - Pluggable filesystem interface
- **Btrfs Framework** - Btrfs metadata structures and stubs

### 🟡 Partially Implemented
- Superblock reading and validation
- Inode structure definitions
- File operation framework (open/read/stat)

### ⏳ Not Yet Implemented
- B-tree navigation algorithm
- Inode lookup from path
- File content reading from extents
- Directory listing
- Write operations (COW)
- Snapshots and subvolumes

---

## Key Concepts

### Block Device Abstraction

Acts as a middle layer between VFS and physical storage:

```
┌─────────────────────┐
│   Application       │
├─────────────────────┤
│   VFS Layer         │
├─────────────────────┤
│ Filesystem (Btrfs)  │
├─────────────────────┤
│ Block Device Layer  │ ← Generic interface
├─────────────────────┤
│   ATA Driver        │ ← Can be replaced with SATA/USB/etc
├─────────────────────┤
│   Hardware Disk     │
└─────────────────────┘
```

### Virtual Filesystem

Allows multiple filesystem types to coexist:

```c
User calls: vfs_open("/etc/hostname")
  ↓
VFS looks up mount point "/"
  ↓
Found: "/" mounted as "btrfs"
  ↓
Call: btrfs_open("/etc/hostname")
  ↓
Btrfs navigates trees to find file
```

### Btrfs B-tree Structure

Optimized tree for fast lookups:

```
Key = (ObjectID, Type, Offset)
│
├─ (1, INODE_ITEM, 0)      ← Root directory inode
├─ (1, DIR_ITEM, 1)        ← "boot" entry
├─ (1, DIR_ITEM, 2)        ← "etc" entry
├─ (1, DIR_ITEM, 3)        ← "home" entry
│
├─ (2, INODE_ITEM, 0)      ← /boot inode
├─ (2, EXTENT_DATA, 0)     ← File block 0
├─ (2, EXTENT_DATA, 4096)  ← File block 1
│
├─ (3, INODE_ITEM, 0)      ← /etc inode
├─ (3, DIR_ITEM, 1)        ← "hostname" entry
│
└─ (4, INODE_ITEM, 0)      ← /etc/hostname inode
  └─ (4, EXTENT_DATA, 0)   ← File contents
```

---

## Directory Structure

```
kernel/
├── block.c / block.h              Block device manager
├── drivers/
│   └── ata.c / ata.h              ATA PIO driver
└── fs/
    ├── vfs.c / vfs.h              Virtual filesystem
    └── btrfs.c / btrfs.h          Btrfs filesystem

BTRFS_IMPLEMENTATION.md             Architecture documentation
BUILD_INTEGRATION.md                Build system instructions
```

---

## Data Flow Example: Reading a File

### Step 1: Application Issues Read Syscall
```c
fd = syscall(SYS_OPEN, "/home/user/data.txt");
bytes_read = syscall(SYS_READ, fd, buffer, 1024);
```

### Step 2: Syscall Handler Routes to VFS
```
Kernel: sys_read(fd, buffer, 1024)
  ↓
VFS: vfs_read(fd, buffer, 1024)
  → Checks which filesystem owns this fd
  ↓
Btrfs: btrfs_read(fd, buffer, 1024)
```

### Step 3: Btrfs Locates File
```
Current position in file: offset 0
File descriptor points to inode 1234
  ↓
Query: "What extents store file data starting at offset 0?"
  ↓
B-tree search:
  1. Start at root node
  2. Search for key (1234, EXTENT_DATA, 0)
  3. Navigate down tree levels
  4. Find extent item: "data stored at physical blocks X-Y"
```

### Step 4: Block Device Reads Data
```
Btrfs: "Read blocks 512-513 containing file data"
  ↓
Block Device: block_read("ata0", 512, 2, buffer)
  ↓
ATA Driver: Read sectors 512-513 from disk
```

### Step 5: Data Returned to User
```
Disk → ATA → Block Layer → Btrfs → VFS → Syscall → User Application
 ↓      ↓         ↓           ↓       ↓       ↓           ↓
Raw   Sectors  Abstracts   Locates Routes  Copies    Receives
sectors        devices     extents  calls   to ring3   data
```

---

## Btrfs Superblock Format

Located at LBA 0 (first 4096 bytes):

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

```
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
| FILE | 1 | Regular file |
| DIR | 2 | Directory |
| SYMLINK | 7 | Symbolic link |
| BLOCK | 3 | Block device |
| CHAR | 4 | Character device |
| FIFO | 5 | FIFO/pipe |
| SOCKET | 6 | Unix socket |

---

## Open Questions for Implementation

### B-Tree Traversal
- Which is the most efficient search algorithm?
- How to handle unbalanced trees?
- Caching strategy for frequently accessed nodes?

### Extent Management
- How to track free space?
- Allocation strategy (first-fit, best-fit)?
- Defragmentation approach?

### Consistency
- Transaction support for COW?
- Journal for crash recovery?
- Checksum validation frequency?

### Performance
- Read-ahead for sequential access?
- LRU cache for inodes/extents?
- Lazy write-back of metadata?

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
