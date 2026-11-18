# Btrfs On-Disk Format (NovaT_OS Implementation)

**Last Updated:** September 2, 2026

---

## Overview

NovaT_OS implements a **read-only Btrfs subset** with **Phase 1 in-memory write support**. This document describes the on-disk structures as understood by the kernel implementation.

---

## 1. Superblock (Sector 0, 4KB)

Located at physical byte offset 0 (LBA 0). Size: 4096 bytes.

```bash
┌────────────────────────────────────────────────────────────────────┐
│ Offset │ Size │ Field                    │ Description            │
├────────┼──────┼──────────────────────────┼────────────────────────┤
│ 0x000  │ 32B  │ checksum                 │ BLAKE2B-256 of block   │
│ 0x020  │ 16B  │ fsid                     │ Filesystem UUID        │
│ 0x030  │ 8B   │ bytenr                   │ Physical addr of block │
│ 0x038  │ 8B   │ flags                    │ Filesystem flags       │
│ 0x040  │ 8B   │ magic                    │ "_BHRfS_M" (0x4D53465F)│
│ 0x048  │ 8B   │ generation               │ Transaction generation │
│ 0x050  │ 8B   │ root                     │ Root tree bytenr       │
│ 0x058  │ 8B   │ chunk_root               │ Chunk tree bytenr      │
│ 0x060  │ 8B   │ log_root                 │ Log tree bytenr        │
│ 0x068  │ 8B   │ log_root_transid         │ Log tree transid       │
│ 0x070  │ 8B   │ total_bytes              │ Total FS bytes         │
│ 0x078  │ 8B   │ bytes_used               │ Used bytes             │
│ 0x080  │ 8B   │ root_dir_objectid        │ Root dir inode (256)   │
│ 0x088  │ 8B   │ num_devices              │ Device count           │
│ 0x090  │ 4B   │ sectorsize               │ Sector size (4096)     │
│ 0x094  │ 4B   │ nodesize                 │ Node/leaf size (4096)  │
│ 0x098  │ 4B   │ leafsize                 │ Leaf size (4096)       │
│ 0x09C  │ 4B   │ stripesize               │ Stripe size            │
│ 0x0A0  │ 4B   │ sys_chunk_array_size     │ System chunk array     │
│ 0x0A4  │ 8B   │ chunk_root_generation    │ Chunk root gen         │
│ 0x0AC  │ 8B   │ compat_flags             │ Compatible features    │
│ 0x0B4  │ 8B   │ compat_ro_flags          │ Compat read-only       │
│ 0x0BC  │ 8B   │ incompat_flags           │ Incompatible features  │
│ 0x0C4  │ 2B   │ csum_type                │ Checksum type (0=BLAKE2B)│
│ 0x0C6  │ 1B   │ root_level               │ Root tree level        │
│ 0x0C7  │ 1B   │ chunk_root_level         │ Chunk root level       │
│ 0x0C8  │ 1B   │ log_root_level           │ Log root level         │
│ 0x0C9  │ 247B │ reserved                 │ Padding to 4KB         │
└────────┴──────┴──────────────────────────┴────────────────────────┘
```

### Verification (in `btrfs_mount()`)

```c
// Magic check
if (sb.magic[0] != '_' || sb.magic[1] != 'B' || sb.magic[2] != 'H') fail;

// BLAKE2B checksum
memcpy(expected, raw_buf, 32);
memset(raw_buf, 0, 32);
blake2b(calc, 32, raw_buf, 4096);
if (memcmp(calc, expected, 32) != 0) warn("checksum mismatch");
```

---

## 2. Tree Nodes (4KB Blocks)

All tree nodes (internal + leaves) are 4096 bytes (nodesize).

### Node Header (256 bytes at start of block)

```bash
┌────────────────────────────────────────────────────────────────────┐
│ Offset │ Size │ Field                    │ Description            │
├────────┼──────┼──────────────────────────┼────────────────────────┤
│ 0x000  │ 32B  │ csum                     │ BLAKE2B-256            │
│ 0x020  │ 16B  │ fsid                     │ Filesystem UUID        │
│ 0x030  │ 8B   │ bytenr                   │ Physical address       │
│ 0x038  │ 8B   │ flags                    │ Node flags             │
│ 0x040  │ 16B  │ chunk_uuid               │ Chunk UUID             │
│ 0x050  │ 8B   │ generation               │ Tree generation        │
│ 0x058  │ 8B   │ owner                    │ Tree ID (root=1, etc)  │
│ 0x060  │ 4B   │ nritems                  │ Number of items        │
│ 0x064  │ 1B   │ level                    │ 0=leaf, >0=internal   │
│ 0x065  │ 155B │ reserved                 │ Padding                │
└────────┴──────┴──────────────────────────┴────────────────────────┘
```

### Internal Node (level > 0)

After header: array of `btrfs_key_ptr_t` (32 bytes each):

```c
typedef struct {
    btrfs_key_t key;      // 24 bytes: objectid(8) + type(1) + offset(8) + pad(7)
    uint64_t blockptr;    // Child block physical bytenr
    uint64_t generation;  // Child generation
} btrfs_key_ptr_t;
```

**Key ordering**: Sorted by key (objectid, type, offset). Binary search used.

### Leaf Node (level = 0)

After header:

1. **Item headers** (24 bytes each, grow from header end)
2. **Item payloads** (grow from block end backward)

```bash
Leaf Block (4096 bytes):
┌─────────────────────────────────────────────────────────────┐
│ Header (256B)                                               │
├─────────────────────────────────────────────────────────────┤
│ Item[0]  (btrfs_item_t)  ──┐                                │
│ Item[1]  (btrfs_item_t)    │  nritems × 24 bytes            │
│ ...                         │  (sorted by key)               │
│ Item[n-1] (btrfs_item_t)  ─┘                                │
├─────────────────────────────────────────────────────────────┤
│                         │                                    │
│         Free space         │  (grows from both ends)        │
│                         │                                    │
├─────────────────────────────────────────────────────────────┤
│ Payload[n-1]  ◄────────────┐                                │
│ ...                         │  Variable size payloads       │
│ Payload[0]  ◄──────────────┘  (offset from block end)       │
└─────────────────────────────────────────────────────────────┘
```

```c
typedef struct {
    btrfs_key_t key;      // 24 bytes
    uint32_t offset;      // Offset from block end to payload
    uint32_t size;        // Payload size in bytes
} btrfs_item_t;
```

**Payload access**: `payload_ptr = block_end - item.offset`

---

## 3. Key Structure (24 bytes)

Universal key format for all items:

```c
typedef struct {
    uint64_t objectid;    // Inode number, tree ID, etc.
    uint8_t  type;        // Item type (see below)
    uint64_t offset;      // File offset, transid, etc.
} btrfs_key_t;
```

### Key Types (from `btrfs.h`)

| Type | Value | Name | Payload |
| ------ | ------- | ------ | --------- |
| 1 | `BTRFS_INODE_ITEM` | Inode metadata | `btrfs_inode_item_t` |
| 12 | `BTRFS_INODE_REF` | Directory entry (name → inode) | name + index |
| 13 | `BTRFS_INODE_EXTREF` | Extended ref (for hardlinks) | parent + name + index |
| 84 | `BTRFS_DIR_ITEM` | Dir entry (name → location) | `btrfs_dir_item_t` |
| 96 | `BTRFS_DIR_INDEX` | Dir index (for readdir) | index + name |
| 108 | `BTRFS_EXTENT_DATA` | File extent (data) | `btrfs_extent_data_t` |
| 128 | `BTRFS_EXTENT_CSUM` | Checksums for extent | checksum array |
| 132 | `BTRFS_ROOT_ITEM` | Root tree item | `btrfs_root_item_t` |
| 156 | `BTRFS_ROOT_REF` | Root reference | name |
| 168 | `BTRFS_EXTENT_ITEM` | Extent allocation | `btrfs_extent_item_t` |
| 176 | `BTRFS_TREE_BLOCK_REF` | Tree block backref | (empty) |
| 178 | `BTRFS_EXTENT_DATA_REF` | Data extent backref | root + owner + offset |
| 192 | `BTRFS_BLOCK_GROUP_ITEM` | Block group info | `btrfs_block_group_item_t` |

**Key ordering**: `(objectid, type, offset)` lexicographic.

---

## 4. Important Item Payloads

### Inode Item (`BTRFS_INODE_ITEM`, type=1)

```c
typedef struct {
    uint64_t generation;    // Creation transid
    uint64_t transid;       // Last modification transid
    uint64_t size;          // File size in bytes
    uint64_t nbytes;        // Disk bytes used (with COW)
    uint64_t block_group;   // Block group
    uint32_t nlink;         // Hard link count
    uint32_t uid;           // User ID
    uint32_t gid;           // Group ID
    uint32_t mode;          // File mode (type + perms)
    uint64_t rdev;          // Device ID (if special)
    uint64_t flags;         // Inode flags (compress, etc.)
    uint64_t sequence;      // Sequence number
} btrfs_inode_item_t;
```

**Mode bits** (POSIX-compatible):

```bash
S_IFMT  0xF000  // File type mask
S_IFREG 0x8000  // Regular file
S_IFDIR 0x4000  // Directory
S_IFLNK 0xA000  // Symlink
S_IFCHR 0x2000  // Char device
S_IFBLK 0x6000  // Block device
S_IFIFO 0x1000  // FIFO
S_IFSOCK 0xC000 // Socket
```

### Directory Item (`BTRFS_DIR_ITEM`, type=84)

```c
typedef struct {
    uint64_t location;    // Referenced inode (objectid)
    uint64_t transid;     // Transaction ID
    uint16_t data_len;    // Extra data length
    uint16_t name_len;    // Name length
    uint8_t  type;        // File type (DT_REG=1, DT_DIR=2, etc.)
    char     name[];      // Variable: name (no null terminator)
} btrfs_dir_item_t;
```

### File Extent Data (`BTRFS_EXTENT_DATA`, type=108)

```c
typedef struct {
    uint64_t generation;
    uint64_t ram_bytes;       // Decompressed size
    uint8_t  compression;     // 0=none, 1=zlib, 2=lzo
    uint8_t  encryption;      // 0=none
    uint16_t other_encoding;  // Reserved
    uint8_t  type;            // 0=inline, 1=regular extent
    // Payload follows:
    // if type==0: inline data (ram_bytes)
    // if type==1: btrfs_file_extent_t
} btrfs_extent_data_t;
```

### Regular File Extent (follows extent_data if type=1)

```c
typedef struct {
    uint8_t  type;            // 1 = regular
    uint8_t  reserved[7];
    uint64_t disk_bytenr;     // Physical disk address (bytes)
    uint64_t disk_num_bytes;  // Compressed size on disk
    uint64_t offset;          // Logical offset in file
    uint64_t num_bytes;       // Logical size (uncompressed)
} btrfs_file_extent_t;
```

**Extent types**:

- **Inline** (type=0): Small files stored directly in leaf
- **Regular** (type=1): Points to physical extent on disk
- **Preallocated** (type=2): Reserved space, no data yet

---

## 5. Tree Structure

### Root Tree (objectid = 1)

- Contains `ROOT_ITEM` for each subvolume/snapshot
- Key: `(1, BTRFS_ROOT_ITEM, root_id)`

### Chunk Tree (objectid = 2)

- Maps logical → physical address ranges
- Key: `(2, BTRFS_CHUNK_ITEM, offset)`

### FS Tree (objectid = root_dir_objectid, typically 256)

- Main filesystem tree
- Contains inodes, dir items, extent data
- Key: `(inode_num, type, offset)`

---

## 6. NovaT_OS Implementation Details

### Supported Operations (Read-Only)

| Operation | Implementation |
| ----------- | --------------- |
| `open(path)` | `btrfs_resolve_path()` → walk dir items |
| `read(fd, buf, size)` | `btrfs_read()` → extent data lookup |
| `readdir(path)` | `btrfs_readdir()` → scan DIR_ITEM in leaf |
| `stat(path)` | `btrfs_stat()` → read INODE_ITEM |

### Path Resolution (`btrfs_resolve_path`)

```bash
Input: "/dir1/dir2/file"
1. Start at root_dir_objectid (from superblock)
2. For each component:
   - Search DIR_ITEM in current dir inode
   - Get child inode (location field)
3. Return final inode number
```

### Extent Reading (`btrfs_read`)

```bash
For position P, size S:
1. Search EXTENT_DATA key (inode, type=108, offset=P)
2. If exact match: use it
3. If not found: use previous extent (may cover P)
4. For each extent:
   - Inline: copy from leaf payload
   - Regular: read disk sectors (block cache)
   - Handle holes (zero-fill between extents)
```

### Phase 1 Write Support (In-Memory)

Phase 1 in-memory CoW write support is documented in **[ARCHITECTURE.md §7](../ARCHITECTURE.md#7-filesystem-architecture)**. This document focuses on the on-disk format; write support does not modify on-disk structures.

### Block Cache Integration

The block cache layer is documented in **[ARCHITECTURE.md §6](../ARCHITECTURE.md#6-memory-management)**. All disk reads go through `block_cache_read()` (64-entry LRU with writeback).

---

## 7. Checksums

### BLAKE2B-256

- Used for: superblock, all tree nodes
- 32-byte hash
- Algorithm: `blake2b()` in `kernel/crypto.c`

### Node Checksum Verification

```c
// In btrfs_verify_node():
memcpy(expected, node->hdr->csum, 32);
memset(node->hdr->csum, 0, 32);
blake2b(calc, 32, node->buf, 4096);
memcpy(node->hdr->csum, expected, 32);
if (memcmp(calc, expected, 32) != 0) fail;
```

---

## 8. Limitations & Assumptions

| Aspect | Assumption |
| -------- | ------------ |
| Sector size | 4096 bytes (nodesize) |
| Leaf/Node size | 4096 bytes |
| Checksum | BLAKE2B-256 only |
| Compression | Not supported (reads fail) |
| RAID/Profiles | Single device only |
| Subvolumes | Not implemented |
| Snapshots | Not implemented |
| Quotas | Not implemented |
| Extended attrs | Not implemented |

---

## 9. Future Phases

| Phase | Scope |
| ------- | ------- |
| 2 | Transaction log / WAL for metadata atomicity |
| 3 | Extent allocation, block group management, `write`/`truncate` |
| 4 | fsck/repair utilities |

---

## 10. References

- [Btrfs Wiki - Disk Format](https://btrfs.wiki.kernel.org/index.php/Disk_Format)
- [Btrfs Source - fs/btrfs/disk-io.c](https://git.kernel.org/pub/scm/linux/kernel/git/torvalds/linux.git/tree/fs/btrfs/disk-io.c)
- `kernel/fs/btrfs.c`, `kernel/fs/btrfs_tree.c`, `kernel/fs/btrfs.h`
- **[ARCHITECTURE.md](../ARCHITECTURE.md)** — Btrfs read/write paths, block cache, Phase 1 CoW

---

## 11. Revision History

| Date | Changes |
| ------ | --------- |
| 2026-09-04 | Removed Phase 1 write support and block cache sections (now in ARCHITECTURE.md); added cross-references |
| 2026-09-02 | Initial Btrfs on-disk format documentation |
| 2026-11-09 | Typo and Mardown warnings change |
