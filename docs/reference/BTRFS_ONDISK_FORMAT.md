# Btrfs On-Disk Format (NovaT_OS Read Path, S1 Journal, S2 Mutation, S3 Data, A3 Extent Tree)

**Last Updated:** December 15, 2026

## Overview

NovaT_OS implements a **read-only Btrfs VFS subset** for S0, a separate
**block-level redo journal** for S1, **metadata tree mutation** for S2, a
**range-based file data path** for S3/A1, and **extent-tree maintenance** for
A3. It reads filesystems created by standard tooling; the structures below are
the published on-disk layout (`btrfs-dev-docs`, `trees.txt`, `chunks.txt`,
`checksums.txt`), not a simplified private format. The VFS read path does not
mutate disk state; S1 commits raw block images through a journal in Btrfs's
reserved first megabyte (section 9); S2 rebuilds the metadata trees on images
that carry a NovaT allocator block (section 10); A3 rebuilds the extent tree and
per-chunk block-group accounting in the same transaction (section 11); and S3
rewrites file data blocks with checksums and commits the checksum, filesystem,
extent, and root trees through the same journal (section 12).

Supported configuration:

| Aspect                    | Supported                                                                        |
| ------------------------- | -------------------------------------------------------------------------------- |
| Devices                   | Exactly one (`num_devices == 1`, stripe `devid == 1`)                            |
| Profiles                  | Single copy only: no `DUP`/`RAID*` profile bits; mixed block groups are accepted |
| Sector / node / leaf size | 4096 bytes for all three                                                         |
| Checksum                  | `csum_type = 3` (BLAKE2b-256) for metadata and data                              |
| Compression               | None (`compression == 0`); compressed extents are rejected                       |
| Encryption                | None (`encryption == 0`)                                                         |
| Trees read                | Chunk, root, filesystem (5), checksum (7); extent tree (2) when present          |

Accepted `incompat_flags` bits: `MIXED_BACKREF`, `MIXED_GROUPS`,
`EXTENDED_IREF`, `SKINNY_METADATA`, `NO_HOLES`. Any other incompatible bit,
any unknown compatible bit, and the `BLOCK_GROUP_TREE` read-only feature are
rejected at mount time instead of being misread.

Source: `kernel/include/fs/btrfs.h`, `kernel/include/fs/btrfs_tree.h`,
`kernel/fs/btrfs/btrfs.c`, `kernel/fs/btrfs/btrfs_tree.c`.

---

## 1. Superblock

The primary superblock is at **physical byte offset `0x10000`** (not sector 0)
and is 4096 bytes. The kernel reads it in 512-byte sectors through the block
cache and verifies it in `btrfs_verify_superblock()`.

```text
Offset  Size  Field
0x000   32    checksum            BLAKE2b-256 over bytes 32..4095
0x020   16    fsid
0x030   8     bytenr              must equal 0x10000
0x038   8     flags
0x040   8     magic               "_BHRfS_M"
0x048   8     generation
0x050   8     root                root tree logical bytenr
0x058   8     chunk_root          chunk tree logical bytenr
0x060   8     log_root
0x068   8     log_root_transid
0x070   8     total_bytes
0x078   8     bytes_used
0x080   8     root_dir_objectid
0x088   8     num_devices         must be 1
0x090   4     sectorsize          must be 4096
0x094   4     nodesize            must be 4096
0x098   4     leafsize            must equal nodesize
0x09C   4     stripesize
0x0A0   4     sys_chunk_array_size
0x0A4   8     chunk_root_generation
0x0AC   8     compat_flags
0x0B4   8     compat_ro_flags
0x0BC   8     incompat_flags
0x0C4   2     csum_type           must be 3 (BLAKE2b-256)
0x0C6   1     root_level
0x0C7   1     chunk_root_level
0x0C8   1     log_root_level
0x0C9   98    dev_item
0x12B   256   label
0x32B   2048  sys_chunk_array
```

### Mount-time validation

`btrfs_mount()` rejects the image unless all of the following hold:

1. BLAKE2b-256 of bytes `32..4095` matches `checksum`.
2. `magic == "_BHRfS_M"` and `bytenr == 0x10000`.
3. `sectorsize == nodesize == leafsize == 4096`.
4. `num_devices == 1` and `csum_type == 3`.
5. `compat_flags`, `compat_ro_flags`, and `incompat_flags` contain no bit
   outside the supported masks.
6. `0 < sys_chunk_array_size <= 2048`.
7. `total_bytes >= nodesize * 8`.

The label is copied into the filesystem state and reported by `mount`.

---

## 2. System Chunk Array and Logical Mapping

`sys_chunk_array` bootstraps logical-to-physical translation before the chunk
tree can be read. It is a packed sequence of records:

```text
btrfs_key_t   (17 bytes, type must be BTRFS_CHUNK_ITEM = 228, offset = logical)
btrfs_chunk_t (48 bytes)
btrfs_stripe_t[num_stripes] (32 bytes each)
```

`btrfs_chunk_t`:

```c
uint64_t length;         /* chunk length, multiple of 4096 */
uint64_t owner;
uint64_t stripe_len;
uint64_t type;           /* block-group flags */
uint32_t io_align;
uint32_t io_width;
uint32_t sector_size;
uint16_t num_stripes;    /* must be 1 */
uint16_t sub_stripes;
```

`btrfs_stripe_t`:

```c
uint64_t devid;          /* must be 1 */
uint64_t offset;         /* physical byte offset of the stripe */
uint8_t  dev_uuid[16];
```

Each record must have `key.type == BTRFS_CHUNK_ITEM`, `num_stripes == 1`,
`stripe.devid == 1`, no profile bits in `chunk.type`, and a non-zero length that
is a multiple of 4096. The array must be consumed exactly: trailing bytes or a
missing record are rejected. Up to `BTRFS_MAX_CHUNK_MAPS` (16) mappings are
kept.

`btrfs_map_logical()` maps a logical address `L` by finding the chunk with
`chunk.logical <= L < chunk.logical + chunk.length` and returning
`chunk.physical + (L - chunk.logical)`.

---

## 3. Tree Blocks

Every tree block is one 4096-byte node whose header is **101 bytes**:

```c
typedef struct {
    uint8_t  csum[32];      /* BLAKE2b-256 over bytes 32..4095 */
    uint8_t  fsid[16];
    uint64_t bytenr;        /* logical address of this block */
    uint64_t flags;
    uint8_t  chunk_uuid[16];
    uint64_t generation;
    uint64_t owner;         /* tree id */
    uint32_t nritems;
    uint8_t  level;         /* 0 = leaf, >0 = internal */
} __attribute__((packed)) btrfs_node_header_t;
```

`btrfs_load_node()` verifies the checksum, then checks that `bytenr`, `fsid`,
`level`, and `owner` are plausible and that the item/pointer array fits inside
the block. A mismatch is reported and fails the read; it never panics.

### Internal node (level > 0)

An array of 33-byte key pointers follows the header:

```c
typedef struct {
    btrfs_key_t key;        /* highest key in the child */
    uint64_t blockptr;      /* child logical address */
    uint64_t generation;
} __attribute__((packed)) btrfs_key_ptr_t;
```

### Leaf (level == 0)

Item headers grow forward from the end of the header; payloads grow backward
from the end of the block. The item header is **25 bytes**:

```c
typedef struct {
    btrfs_key_t key;
    uint32_t offset;        /* payload start relative to the end of the header */
    uint32_t size;
} __attribute__((packed)) btrfs_item_t;
```

The payload is at `block + BTRFS_HEADER_SIZE + item.offset`. The kernel checks
that each item lies inside the block and that payloads do not overlap the item
array.

### Search path

`btrfs_path_t` keeps only the addresses, child indexes, and item counts of the
nodes on the root-to-leaf chain (about 140 bytes), because a kernel task stack
is 8 KiB. Nodes are reloaded on demand from the block cache; the caller supplies
the buffers for the current leaf.

---

## 4. Keys

Keys are **17 bytes, packed**:

```c
typedef struct {
    uint64_t objectid;
    uint8_t  type;
    uint64_t offset;
} __attribute__((packed)) btrfs_key_t;
```

Ordering is `(objectid, type, offset)`. Item types used by the read path:

| Value | Name          | Payload                                      |
| ----- | ------------- | -------------------------------------------- |
| 1     | `INODE_ITEM`  | inode metadata (160 bytes on disk)           |
| 84    | `DIR_ITEM`    | directory entry keyed by the name hash       |
| 96    | `DIR_INDEX`   | directory index (not required for `readdir`) |
| 108   | `EXTENT_DATA` | file extent (53-byte header)                 |
| 128   | `EXTENT_CSUM` | checksums for a logical range                |
| 132   | `ROOT_ITEM`   | tree root descriptor                         |
| 228   | `CHUNK_ITEM`  | chunk mapping                                |

The read path ignores item types it does not need; it never modifies the tree.

---

## 5. Item Payloads Used

### Inode item (type 1)

Only the prefix through `sequence` is read (the fields share the on-disk
offsets):

```c
uint64_t generation, transid, size, nbytes, block_group;
uint32_t nlink, uid, gid, mode;
uint64_t rdev, flags, sequence;
```

`mode` uses the POSIX `S_IFMT` bits (`0x4000` directory, `0x8000` regular file).
`stat` exposes `size`, `mode`, `nlink`, `uid`, and `gid`.

### Directory item (type 84)

```c
typedef struct {
    btrfs_key_t location;   /* 17-byte disk key; objectid is the inode */
    uint64_t transid;
    uint16_t data_len;      /* extra data, currently skipped */
    uint16_t name_len;
    uint8_t  type;          /* BTRFS_FT_* */
} __attribute__((packed)) btrfs_dir_item_t;
```

The name follows the struct and is **not** NUL-terminated. `btrfs_dir_lookup()`
scans `DIR_ITEM` items for the directory inode and compares
`(name_len, bytes)`; it does not depend on the Btrfs name hash, so it also works
for entries whose hash offset it does not compute. `readdir()` prints each entry
and notes directories via `btrfs_dir_item_t.type`.

### File extent (type 108)

```c
typedef struct {
    uint64_t generation;
    uint64_t ram_bytes;       /* uncompressed size */
    uint8_t  compression;     /* must be 0 */
    uint8_t  encryption;      /* must be 0 */
    uint16_t other_encoding;
    uint8_t  type;            /* 0 inline, 1 regular, 2 prealloc */
    uint64_t disk_bytenr;     /* logical extent address (regular) */
    uint64_t disk_num_bytes;
    uint64_t offset;          /* offset inside the extent */
    uint64_t num_bytes;       /* logical bytes covered */
} __attribute__((packed)) btrfs_extent_data_t;
```

- **Inline (`type = 0`)**: data follows the header in the leaf; `ram_bytes` is
  the length.
- **Regular (`type = 1`)**: data is at `disk_bytenr + offset`, read through the
  chunk map and verified per 4 KiB sector.
- **Preallocated (`type = 2`)**: reads as zeroes.
- A regular extent with `disk_bytenr == 0`, or a gap between extents, reads as a
  sparse hole (zero fill).

### Extent checksum (type 128)

Key `(objectid = first logical byte, type = 128, offset = covered length)`;
payload is a dense array of 32-byte BLAKE2b digests, one per 4 KiB sector. The
kernel prefers the item at the search index when it covers the sector and falls
back to the preceding item or the previous leaf. A missing or short checksum
item, and a digest mismatch, both fail the read with a diagnostic.

---

## 6. Trees Read

| Tree            | Object ID | Purpose                                                                         |
| --------------- | --------- | ------------------------------------------------------------------------------- |
| Chunk tree      | 3         | Validated at mount; the superblock's system chunk array supplies the mappings   |
| Root tree       | 1         | `ROOT_ITEM` for the filesystem tree (5), checksum tree (7), and extent tree (2) |
| Filesystem tree | 5         | Inodes, directory items, file extents                                           |
| Checksum tree   | 7         | `EXTENT_CSUM` items for data verification                                       |
| Extent tree     | 2         | Allocation records and block-group accounting (loaded when present; section 11) |

`btrfs_mount()` also loads each root's first block and checks its header
`level` and `owner`. A tree whose root block is corrupt fails the mount.

Root items are found at key `(objectid, ROOT_ITEM, 0)` and must contain a
non-zero `bytenr` and a level below `BTRFS_MAX_LEVEL` (8). The filesystem root
directory inode comes from the FS tree's `ROOT_ITEM.root_dirid` (256 when zero).

---

## 7. Read Path

```text
open(path)
  resolve_path: strip the mount prefix, walk components with DIR_ITEM lookups
  read INODE_ITEM, reject directories for cat, record size
read(fd, buf, n)
  lower-bound search (inode, EXTENT_DATA, 0)
  for each extent covering the position:
    inline  -> copy from the leaf payload
    regular -> map logical, read 4 KiB sectors, verify each digest, copy
    prealloc-> zero fill
  gaps and the tail of the file -> zero fill
seek(fd, offset)   rejected past EOF
stat(path)         INODE_ITEM only
readdir(path)      scan DIR_ITEM items for the directory inode
```

`open` also rejects unknown paths with a serial diagnostic instead of
dereferencing a missing inode. Reads are bounded by the recorded file size, so a
truncated or over-long extent cannot run past EOF.

---

## 8. Checksums

- Algorithm: BLAKE2b with a 32-byte digest (`kernel/lib/crypto.c`).
- Superblock: bytes `32..4095`.
- Tree block: bytes `32..4095` of each 4096-byte node.
- Data: each 4 KiB sector of a regular extent is hashed and compared with the
  `EXTENT_CSUM` digest before any byte is copied to the caller.

The BLAKE2b implementation is checked against Python's `hashlib` for the empty
input and lengths around the 64/128-byte block boundaries through 4096 bytes.

---

## 9. Transaction Journal (NovaT S1)

S1 adds a **block-level redo journal** so a transaction can be committed to disk
without writing a Btrfs log tree yet. It lives in the first-megabyte area that
Btrfs reserves below the first chunk, so it does not overlap any chunk mapping:

```text
0x20000  4096  header slot A
0x21000  4096  header slot B
0x22000  ...   up to 128 entry slots, each 512-byte header + 4096-byte payload
0x100000       first chunk (BTRFS_JOURNAL_END)
```

The journal is optional. If neither header slot carries the `NVTJRNL1` magic, or
the magic belongs to another `fsid`, mount ignores the area and the filesystem is
read-only as before. Standard `mkfs.btrfs` images therefore keep mounting.

### Header

```text
Offset  Size  Field
0x00    8     magic "NVTJRNL1"
0x08    4     version (1)
0x0C    4     state: 1 = COMMITTED, 2 = APPLIED
0x10    4     entry_count (<= 128)
0x14    4     reserved
0x18    8     sequence
0x20    16    fsid (must match the superblock)
0x30    32    BLAKE2b-256 over the whole 4096-byte block with this field zeroed
```

Headers alternate by sequence parity, so a torn header write cannot destroy the
last good commit point. Replay selects the valid header with the highest
sequence; if only the older slot is valid, the newer transaction was never
committed and is discarded. A header whose magic matches but whose checksum does
not is treated as an incomplete commit.

### Entry

```text
Offset  Size  Field
0x00    8     magic "NVTJENT1"
0x08    8     target physical byte offset (512-byte aligned)
0x10    4     length (512..4096, multiple of 512)
0x14    4     reserved
0x18    32    BLAKE2b-256 over bytes 0x00..0x17 plus the payload
0x38    ...   payload
```

The checksum covers the target and length as well as the data, and replay
rejects entries that point into the journal area or past the device. Applying an
entry is idempotent, which is what makes replay after a crash during the apply
phase safe.

### Commit protocol

```text
begin        discard any pending in-memory entries
add          copy a block image into the pending transaction
commit       write all entry headers/payloads
             write a COMMITTED header and sync          <-- commit point
             write each entry to its target
             sync, invalidate the block cache
             write an APPLIED header
abort        discard pending entries (a committed transaction is never dropped)
```

Crash behaviour:

| Crash point                          | On-disk result              | Next mount                                         |
| ------------------------------------ | --------------------------- | -------------------------------------------------- |
| before COMMITTED header sync         | previous header still valid | transaction discarded (pre-commit state)           |
| after COMMITTED header, before apply | COMMITTED header            | replay applies all entries                         |
| during apply                         | COMMITTED header            | replay re-applies all entries (idempotent)         |
| during APPLIED header write          | newest header torn          | fall back to the COMMITTED header and replay again |

Replay runs in `btrfs_mount()` after the superblock is validated but before any
tree root is read, and the superblock is re-read afterwards in case a transaction
updated it.

Entry slots are reused by the next transaction, so a new transaction must not
start while an earlier one is COMMITTED but not yet applied. `btrfs_journal_commit()`
preserves that invariant by applying the entries and writing the APPLIED header
before it returns, and a mount replays any committed transaction before user code
can begin another one.

`make btrfs-trans-test` covers the commit point, crash replay, a normal commit,
an aborted commit, and torn-header recovery on a disposable `q35`/AHCI fixture.

### Limits

- This is not a Btrfs log tree. An image mutated through this journal is not
  expected to mount in another Btrfs implementation.
- S2 connects metadata tree writes to the journal; S3 connects data blocks,
  checksum-tree writes, and the filesystem/root trees in one journaled commit.
- One device and 512-byte sectors are assumed, and physical-media power loss is
  not tested.

## 10. Tree Mutation (NovaT S2)

S2 makes the metadata trees writable on images that carry a NovaT allocation
state block. The mutation path is a **rebuild**, not an in-place B-tree edit:

1. Walk the tree and collect every item into a key-ordered in-memory list.
2. Apply the transaction's insert/replace/delete operations to that list.
3. Repack the leaves and internal nodes bottom-up. Items are packed greedily
   until a node is full, so a growing tree splits and a shrinking tree merges
   without a separate split/merge algorithm.
4. CoW-allocate a new block for every repacked node and journal the whole set of
   writes (section 9).
5. After the journal commit point, swap the FS-tree root, the checksum-tree root,
   the extent-tree root, the root-tree root, and the superblock root
   pointer/generation.

A failure before the commit point aborts the journal, rolls the allocator back to
its pre-transaction snapshot, and leaves the mounted generation untouched.

### Allocator state block

Because the Btrfs extent tree is rebuilt only from information the transaction
already has, NovaT keeps its own allocation record in one reserved block of the
mixed chunk. The fixture generator writes it at logical/physical `0x230000`; the
kernel refuses a read-write mount when the block is missing, so a standard
`mkfs.btrfs` image stays read-only. Section 11 records how the extent tree is
kept consistent with this state block.

| Offset | Size  | Field                                                             |
| ------ | ----- | ----------------------------------------------------------------- |
| `0x00` | 8     | magic `NVTALLOC`                                                  |
| `0x08` | 4     | version (`2`)                                                     |
| `0x0C` | 4     | free-range count (pairs in `free[]`)                              |
| `0x10` | 8     | allocation cursor (next free logical byte)                        |
| `0x18` | 8     | chunk start                                                       |
| `0x20` | 8     | chunk length                                                      |
| `0x28` | 8     | `next_inode`                                                      |
| `0x30` | 8     | `next_dir_index`                                                  |
| `0x38` | 8     | `bytes_used`                                                      |
| `0x40` | 32    | BLAKE2b-256 over the whole 4096-byte block with this field zeroed |
| `0x60` | 8×500 | 250 free ranges, each `(start logical byte, block count)`         |

Version 2 stores coalesced ranges instead of single blocks, because a range
write or truncate can release megabytes in one transaction. A contiguous run
appends at the cursor, which keeps a file's extents physically sequential, and
falls back to a free range large enough for the whole run. A single metadata
block reuses the tail of the newest free range, then the cursor. Freed blocks
are queued in memory and merged into the persisted free list only when the
transaction commits, so a block that the old generation still references is
never handed out before the new tree is durable. Adjacent ranges are coalesced on
insert, and a range that ends at the cursor is folded back into the cursor in
`prepare_commit`, after which the transaction can still roll back. Freeing a
block outside the allocator's chunk is a no-op (it belongs to a chunk the extent
tree would own), and the state block itself is never freed.

### Items written

| Operation | Items                                                                                                                                                |
| --------- | ---------------------------------------------------------------------------------------------------------------------------------------------------- |
| `create`  | new `INODE_ITEM`, parent `DIR_ITEM` (CRC32C name hash), parent `DIR_INDEX`, child `INODE_REF`, updated parent `INODE_ITEM`                           |
| `mkdir`   | same as `create` with the directory mode/`nlink`                                                                                                     |
| `rename`  | delete the old `DIR_ITEM`/`DIR_INDEX`/`INODE_REF`, insert the new ones, update the new parent                                                        |
| `unlink`  | delete the `DIR_ITEM`/`DIR_INDEX`/`INODE_ITEM`/`INODE_REF` and every `EXTENT_DATA` item, free the inode's data extents, decrement the parent `nlink` |

The directory name hash is CRC32C with the reflected polynomial `0x82F63B78`,
initial value `0xFFFFFFFE`, and no final XOR, matching the fixture and Btrfs
`DIR_ITEM` key offsets. `DIR_INDEX` offsets come from the persisted
`next_dir_index`.

S2 writes metadata only; S3 (section 12) adds file data writes, checksum-tree
pruning, and data-block checksums, and A3 (section 11) records every live data
extent and every new tree block in the extent tree. The `NVTALLOC` block remains
the allocator's authority, and the rebuilt extent tree must agree with it.

### Verified behaviour

`make btrfs-mutate-test` boots one disposable `NOVATBTRFSMUT` fixture three times:

- boot 1 creates a directory and files, renames one entry, unlinks another,
  forces a leaf split, remounts, and verifies the persisted entries;
- boot 2 cold-boots that state, unlinks the split files to force a merge/repack,
  remounts, creates one more entry, and verifies;
- boot 3 proves the final state survives another cold boot.

The host then walks the on-disk trees independently (checksums, `bytenr`,
`ROOT_ITEM`, `DIR_ITEM` names), validates the allocator state block, and requires
the superblock generation to advance. The original S0 files must still read back
byte-for-byte.

## 11. Extent Tree and Block Groups (NovaT A3)

A3 rebuilds the Btrfs extent tree on every committed writable transaction, so a
NovaT-created image describes its allocated data and metadata extents in the
standard trees instead of only in the NovaT allocator block. The extent tree is
rebuilt from the new filesystem tree and the transaction's allocator log, not
edited in place, and it is journaled with the other trees. `NVTALLOC` remains the
allocator's authority; the extent tree must agree with it after every commit.

### Mount and root item

`btrfs_mount()` loads `ROOT_ITEM(EXTENT_TREE_OBJECTID)` when the root tree has one
and validates its block pointer and level like the filesystem and checksum roots.
A read-only mount may ignore the extent tree. A writable mount no longer requires
an existing extent tree: if the root item is absent, the first commit inserts it.
Writable mounts still require the `NVTALLOC` state block and
`SKINNY_METADATA` (A3 writes `METADATA_ITEM` records, not full `EXTENT_ITEM`
records for tree blocks).

`btrfs_mount_rw()` rejects an image without `SKINNY_METADATA` with a diagnostic
instead of writing a tree that standard readers would misinterpret.

### Records written

The extent tree holds exactly three kinds of items:

| Record          | Key                                                    | Payload                                                                                                                  | Meaning                                                        |
| --------------- | ------------------------------------------------------ | ------------------------------------------------------------------------------------------------------------------------ | -------------------------------------------------------------- |
| Data extent     | `(disk_bytenr, EXTENT_ITEM(168), disk_num_bytes)`      | `btrfs_extent_item_t` (24 bytes, `refs = 1`, `flags = DATA`) + inline `EXTENT_DATA_REF(178)` + `btrfs_extent_data_ref_t` | One regular or prealloc file extent inside the allocator chunk |
| Metadata extent | `(bytenr, METADATA_ITEM(169), level)`                  | `btrfs_extent_item_t` (`refs = 1`, `flags = TREE_BLOCK`) + inline `TREE_BLOCK_REF(176, offset = owner)`                  | One live tree block in a tracked chunk                         |
| Block group     | `(chunk_logical, BLOCK_GROUP_ITEM(192), chunk_length)` | `btrfs_block_group_item_t`                                                                                               | Accounting for each tracked chunk                              |

The data ref's inline hash is `btrfs hash_extent_data_ref()` over the root
(`FS_TREE_OBJECTID`), inode (`key.objectid` of the file extent), and file offset
(`key.offset`): CRC32C (`0x82F63B78`, initial `0xFFFFFFFF`, no final XOR) over
the three 64-bit values, combined as `(high << 31) ^ low`. The payload carries
`root = FS_TREE`, `objectid = inode`, `offset = file_offset`, and `count = 1`.
NovaT never creates a second reference (no snapshots, clones, or shared extents),
so every record has exactly one ref.

Metadata items are written for every live block of the root, filesystem,
checksum, and extent trees that lies inside the allocator chunk, plus the live
block of the static chunk tree in the SYSTEM chunk (recorded with owner
`CHUNK_TREE_OBJECTID` and its original chunk-root generation). That includes
tree blocks the transaction did not rewrite (for example, an untouched checksum
tree): the commit walks those trees and records their existing blocks.

One `BLOCK_GROUP_ITEM` is written for each tracked chunk: the static SYSTEM
chunk and the allocator's mixed chunk. Each item's `used` is the sum of the
tracked extent lengths inside that chunk, that is data extents plus 4 KiB per
metadata item. It is deliberately not `alloc.bytes_used`, because the
allocator's counter also covers reserved blocks that are not extents.
`chunk_objectid` is `BTRFS_FIRST_CHUNK_TREE_OBJECTID` (256) and `flags` is the
chunk's type (`SYSTEM` for the static chunk, `DATA | METADATA` for the mixed
chunk).

### Planning and commit order

The extent tree is self-referential: its own new blocks need metadata items in
itself, so the block count depends on the item set, which depends on the block
count. The mutation engine resolves this by planning before writing:

1. Rebuild the filesystem tree and (if the transaction touched data) the checksum
   tree, then apply the checksum pruning and additions.
2. Collect the root-tree items into a separate bounded buffer, point the FS,
   checksum, and extent root items at their new roots (the extent root starts as a
   placeholder of the final payload size), and plan the root tree's block layout.
3. Allocate the root tree's blocks first and record each one as a new block, so
   their addresses are known to the extent tree.
4. Walk the previous extent tree and queue its blocks for release, then collect
   one data record per file extent and one metadata record per new or untouched
   tree block, including the static chunk tree's live block in the SYSTEM chunk.
5. Iterate the extent-tree block count: allocate that many blocks, simulate the
   leaf/internal packing with their real addresses, and compare the simulated
   total with the allocation. If the tree needs more, allocate more; if it needs
   fewer, free the excess. The loop is bounded (16 iterations, 512 blocks, 1024
   items) and must converge.
6. Write the real extent root item into the root-tree buffer, materialise the
   extent-tree items in key order (block-group item plus extent records), and
   rebuild the extent tree from the preallocated addresses. The build must consume
   exactly the plan and produce the planned root and level.
7. Rebuild the root tree from its preallocated addresses, prepare the allocator
   state and superblock, and commit the journal. After the commit point, swap the
   mounted FS, checksum, and extent roots and the superblock root.

The commit order is therefore FS tree, checksum tree, root-tree plan/allocation,
old extent release, metadata collection, extent plan, extent tree, root tree,
allocator state, superblock, and finally the journal COMMITTED header. A failure
before the header aborts the journal and rolls the allocator back; a crash after
it replays the complete set of trees.

The rebuild cross-checks itself against the allocator's transaction log: every
surviving allocation must have a record, and every range freed by the transaction
must have no overlapping record. A mismatch fails the commit instead of writing a
tree that disagrees with the allocator.

### Scope and limits

- The static SYSTEM chunk's live chunk-tree block at logical `0x100000` is
  tracked with a metadata item and the SYSTEM chunk's `BLOCK_GROUP_ITEM`; the
  allocator's mixed chunk tracks its data extents and live tree blocks. The
  `NVTALLOC` state block itself is reserved rather than allocated, so it is not
  an extent. General `btrfs check` interoperability is still not claimed.
- There is no shared-reference handling beyond one ref per record, no snapshots
  or clones, no data-relocation or log trees, and no in-place extent-tree edit.
  Each commit rebuilds the whole tree and replaces its root.
- The extent tree counts against the same mutation budget as the other trees
  (`MUT_MAX_ITEMS` = 1024 items and 256 KiB of payload), with at most 512
  extent-tree blocks. A large or fragmented transaction can therefore fail with a
  clear `mutate: extent tree needs ...` diagnostic rather than write a partial
  tree.
- Images without a `NVTALLOC` block, including standard `mkfs.btrfs` output,
  remain read-only. A committed NovaT image is still not a Btrfs log-tree image,
  so another implementation is not expected to replay the NovaT journal.

### Verified behaviour

The fixture generator's `--verify-extents` mode independently walks the root
tree, filesystem tree, checksum tree, and extent tree. It requires a root item for
the extent tree, enumerates every live tree block, and checks that:

- every live tree block in a tracked chunk (the allocator chunk or the static
  SYSTEM chunk) has exactly one metadata item with the matching level and owner,
  and no metadata item points at a dead block;
- every data extent record matches a file extent in the filesystem tree (same
  `disk_bytenr`, length, inode, and file offset), and every file extent inside the
  allocator chunk has a record;
- there are exactly two block-group items, one SYSTEM item matching the static
  chunk and one mixed item matching the allocator chunk; both have
  `chunk_objectid = 256`, the expected flags, and a `used` value equal to the
  tracked extents inside their chunk;
- no record overlaps another, no record lies in a free range or beyond the
  allocator cursor, and the allocator state itself is valid.

`make btrfs-mutate-test` runs the walk after each boot, `make btrfs-data-test`
after the replay and cold-boot boots, and `make storage-crash-test` after each
applied commit, replay, and fallback. The walk is only meaningful after an
applied commit; a pre-commit or crash-before-commit image still has the previous
generation's extent tree.

## 12. Data Path (NovaT S3)

S3 makes file data durable on the same disposable writable images as S2. A write
is a bounded range read-modify-write. The caller's buffer is split into commits
of at most 64 KiB of new data; each commit:

1. collects the inode item and its `EXTENT_DATA` items (at most 256 extents per
   inode);
2. expands the written range to whole 4 KiB blocks and over every extent it
   overlaps, up to 192 KiB;
3. reads only that range back through the verified read path, merges the new
   bytes, and folds in a predecessor extent when the write starts exactly at its
   end and the merged range stays within 128 KiB (the predecessor's data is
   rewritten into the new allocation, so its blocks and checksums can be
   released);
4. allocates one contiguous logical run for the whole range;
5. writes every 4 KiB block to the S1 journal at its mapped physical address and
   hashes it with BLAKE2b-256;
6. adds one `EXTENT_DATA` item keyed `(inode, EXTENT_DATA, file_offset)` with
   `type = FILE_EXTENT_REG`, `disk_bytenr = run start`,
   `disk_num_bytes = covered length`, and `num_bytes` set to the live bytes;
7. adds one batched `EXTENT_CSUM` item per contiguous run keyed
   `(run_start, EXTENT_CSUM, covered length)` whose payload is one 32-byte digest
   per 4 KiB block.

An extent is at most 128 KiB and one file holds at most 256 extents; files are
capped at 16 MiB (128 such extents at the cap) and stay inside the bounded
tree-rebuild and journal budgets. Checksum pruning keeps untouched items and
surviving slices in the collected payload instead of copying the whole checksum
tree, so two 8 MiB files fit the same bounded item-data arena. The inode item's
`generation`, `transid`, `size`, `nbytes`, and timestamps are updated in the same
transaction; `nbytes` only grows.

`btrfs_mutate_commit()` collects the filesystem tree, removes the extents the
write replaced (queuing their data blocks in the allocator and their checksum
ranges for pruning), applies the new items, rebuilds the filesystem tree,
prunes/rebuilds the checksum tree, rebuilds the extent tree and block-group
accounting (section 11), updates the FS, checksum, and extent `ROOT_ITEM`s,
rebuilds the root tree, and journals the superblock and allocator state. The
journal COMMITTED header is the commit point: a crash before it leaves the
previous file intact, a crash after it is replayed before the next mount.
`fsync`/`sync` is a durability barrier because every write commits synchronously.

A write larger than one chunk is committed chunk by chunk. Each chunk is an
independent transaction, so after a crash the file holds the ranges committed
before the crash (a valid prefix for a sequential write), never torn data.

Truncate is tail-only. Growing a file only moves the inode size, so the new
range reads as a hole. Shrinking removes whole extents beyond the new size in
batches of 16 items, then rewrites the single boundary extent with only the
retained prefix; the old extent is released by the removal change. An inode item
update finalizes a size that falls on an extent boundary.

Each committed chunk records its new data run and every tree block written by
the transaction in the extent tree, and updates the tracked SYSTEM and mixed
block groups' `used` bytes, so the extent tree and `NVTALLOC` describe the same
allocation after the commit.

### Verified behaviour

`make btrfs-fsck BTRFS_FSCK_IMAGE=<image>` runs the same read-only host-side
filesystem, checksum, extent-tree, block-group, and allocator walk described
below over any existing image; it reports diagnostics without modifying the image.
The mutation, data, and crash gates reuse that verifier after applied commits.

`make btrfs-data-test` boots one disposable `NOVATBTRFSDATA` fixture four times:

- boot 1 creates `/disk/s3data.bin`, writes and `fsync`s pattern A (8192 bytes),
  reads it back, then stages pattern B (4096 bytes) and stops exactly at the
  journal commit point; the host kills QEMU and verifies that the on-disk tree
  still describes A while the journal is COMMITTED;
- boot 2 replays B, appends pattern C (4096 bytes), truncates the file to 10240
  bytes, `fsync`s, remounts, and verifies B + C[:2048] plus the untouched fixture
  files. It then writes a 1 MiB `/disk/s3large.bin` (full read-back, a 5120-byte
  overwrite at 256 KiB, truncate to 700 KiB, append 100 KiB), writes an 8 MiB
  `/disk/s3huge.bin` (full read-back, truncate to 5 MiB, unlink), writes a
  persistent 12 MiB `/disk/s3mega.bin` (full read-back, verified again after
  replay and cold boot), and stages the last 64 KiB chunk of a three-chunk
  `/disk/s3staged.bin` at the commit point;
- boot 3 replays that staged chunk and verifies the 192 KiB file, the 800 KiB
  large file, the 12 MiB file, the marker, and the original fixture files;
- boot 4 proves the final content of all files and their checksums survive a
  cold boot and that the 8 MiB file's directory entry is gone.

The host independently resolves each file by name, reconstructs its extents,
verifies every data checksum against the checksum tree, compares the bytes, and
requires the allocator generation to advance. After boot 2 it also requires
`s3huge.bin` to be absent from the on-disk tree.

## 13. Durability and Crash Recovery (NovaT S4)

S4 does not add a new on-disk structure. It defines how the S1 journal, S2
mutation path, S3 data path, and A3 extent tree behave under interruption and
when media is corrupt, and it adds a test-only control block outside the Btrfs
format to select a scenario and boot phase.

`make storage-crash-test` places a 24-byte `NVTS4CTL` record at offset `0x1F000`
(between the primary superblock and the journal, outside every chunk and outside
the journal): magic, version, scenario, phase, reserved. The kernel finds the fixture by scanning block devices
for that record, so the selector still works when the superblock is deliberately
corrupted. The crash hook in `btrfs_trans.c` writes and syncs every journal entry
and then halts the CPU either before or after the COMMITTED header; the host kills
QEMU and inspects the image.

| Injected failure                                  | On-disk result                                                                                   | Recovery                                                                                      |
| ------------------------------------------------- | ------------------------------------------------------------------------------------------------ | --------------------------------------------------------------------------------------------- |
| Interruption before the COMMITTED header          | Entry payloads are durable but the previous header still names the last applied transaction      | Replay ignores the incomplete transaction; the previous committed data survives               |
| Interruption after the COMMITTED header           | The transaction is durable and not yet applied                                                   | Mount replays all entries before reading any tree block                                       |
| Torn newest header                                | The newest checksum no longer validates                                                          | Mount uses the previous applied commit and logs the fallback                                  |
| Corrupt superblock                                | Superblock checksum fails before replay                                                          | Mount rejects the image; the device is not written                                            |
| Corrupt metadata tree block                       | Node checksum or owner/level validation fails                                                    | Mount rejects the image; the device is not written                                            |
| Corrupt data block                                | Data sector no longer matches its `EXTENT_CSUM` digest                                           | The read fails and returns no bytes; unrelated files stay readable                            |
| Unlink/create under ENOSPC                        | The transaction cannot allocate; the allocator rolls back                                        | The previous file and directory entries survive; a reboot can still replay and reject cleanly |
| Truncate during OOM                               | Allocation fails before a new tree/root commit                                                   | The previous committed content and extent tree survive                                        |
| Multi-chunk write interrupted at chunk 1, 2, or 3 | Each 64 KiB chunk is an independent transaction; chunks after the interruption are not committed | The next mount replays the committed prefix and verifies every surviving byte and checksum    |

### Recovery procedure

1. Boot from the read-only loader media. Normal boot never mounts a data device
   as root; `mount <dev> /disk rw` is the only write path.
2. A committed journal is replayed before tree validation. A torn newest header
   falls back to the previous applied commit.
3. If the superblock, chunk tree, filesystem tree, checksum tree, or extent tree
   fails validation, mount returns an error and leaves the device untouched.
   Capture the `[btrfs]` diagnostic and stop.
4. If a data checksum fails, do not use the returned bytes; the read reports the
   mismatch and other files remain accessible.
5. Freed blocks are not reused before the commit point, so an interrupted
   transaction preserves the previous generation, including its extent tree; a
   replayed commit replaces the filesystem, checksum, and extent roots together.
6. Run `make btrfs-fsck BTRFS_FSCK_IMAGE=<image>` (or
   `scripts/shell/btrfs-fsck.sh <image>`) for a read-only host-side walk of the
   filesystem, checksum, extent, and allocator metadata. The walk reports
   disagreement and never modifies the image; there is no repair path. Copy the
   diagnostic output and image for offline analysis, and do not mount a rejected
   image read-write.

The control block, crash hook, and scenario dispatch are test-only and are not
part of the on-disk format. Physical power loss and physical media remain
unverified; the matrix uses QEMU/TCG and a host-side process kill.

## 14. Verified Behaviour

`make btrfs-test` builds a `BTRFS_TEST=1` image, generates one valid fixture and
four fault-injected variants, and drives the shell through the QEMU monitor. It
requires:

- mount, chunk map, root tree, path resolution, `readdir`, `cat`, nested path,
  large-file read, seek, sparse hole, `stat`, and data-checksum markers;
- shell `mount ahci1 /disk`, `ls /disk`, `stat /disk/hello.txt`, and
  `cat /disk/hello.txt` over the VFS, including `Size: 23 bytes`;
- `[btrfs] Superblock checksum mismatch`, `[btrfs] Unsupported incompatible
features`, `[btrfs] Node checksum mismatch`, and `[btrfs] Data checksum
mismatch` from the four rejection fixtures;
- no panic, fatal exception, or triple fault, and byte-identical fixtures after
  the run.

The fixture generator/verifier lives in `scripts/python/create-btrfs-fixture.py`.

`make btrfs-trans-test` builds a `BTRFS_TRANS_TEST=1` image and boots a
disposable fixture three times. It requires:

- boot 1 to commit a two-entry transaction and stop at the commit point, with the
  target blocks still holding the old pattern after the host kills QEMU;
- boot 2 to log `journal: replaying committed transaction`, apply both entries
  before mounting, and then pass a normal commit and an aborted commit;
- boot 3, after the host tears the newest header checksum, to log `newest header
is torn, using the previous commit` and converge on the previous state;
- the final journal header to be `APPLIED` and the scratch blocks to hold the
  committed pattern, with no panic or fatal exception.

`make btrfs-mutate-test` is described in section 10: three boots over one
disposable writable fixture, an independent host-side tree walk (including the
extent tree and block group), and an allocator/superblock generation check.

`make btrfs-data-test` is described in section 12: four boots over one disposable
writable fixture, an independent host-side data/checksum walk, an extent-tree
walk, and an allocator/generation check.

`make storage-crash-test` is described in section 13: twelve scenarios covering
the create/read/update/reboot cycle, interrupted commits before and after the
COMMITTED header, torn-header fallback, corruption rejection, unlink/create under
ENOSPC, truncate under OOM, and a three-chunk write interrupted after chunk 1, 2,
or 3. Each boot is followed by a host-side image check, including the extent tree
and allocator state, and the same read-only verifier is exposed as
`make btrfs-fsck BTRFS_FSCK_IMAGE=<image>`.

`make btrfs-test`, `make acpi-test`, and the `BTRFS_TEST` profile also run
deterministic parser mutation fuzz loops in addition to the malformed regression
fixtures; every mutation must be accepted or rejected cleanly.

---

## 15. Limitations

| Aspect                                | Behaviour                                                                                                                                                                |
| ------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| File data writes, truncate            | S3 writes ranges in 64 KiB chunks; extents are at most 128 KiB, at most 256 per file, and files are capped at 16 MiB                                                     |
| Extent tree                           | Rebuilt from scratch each commit; describes one ref per data extent and every live tree block inside the tracked SYSTEM and `NVTALLOC` mixed chunks. No snapshots, clones, or shared refs |
| Block-group accounting                | One `BLOCK_GROUP_ITEM` each for the SYSTEM chunk and the mixed chunk; `used` is the sum of the tracked extents per chunk, not the allocator's reserved-inclusive `bytes_used` |
| Freed-data checksums                  | S3 prunes `EXTENT_CSUM` entries for replaced/unlinked data in the same transaction                                                                                       |
| Writable mount                        | Requires the NovaT allocator block and `SKINNY_METADATA`; standard `mkfs.btrfs` images mount read-only                                                                   |
| Compression (zlib/lzo/zstd)           | Rejected when an extent is compressed                                                                                                                                    |
| Multi-device, RAID, DUP               | Rejected at mount                                                                                                                                                        |
| `BLOCK_GROUP_TREE`                    | Rejected at mount                                                                                                                                                        |
| Snapshots, subvolumes, quotas, xattrs | Not implemented                                                                                                                                                          |
| `..` resolution                       | Only the root directory can be revisited; parent links are not read                                                                                                      |
| Mount point                           | Fixed VFS prefix (`/disk` by default); the normal boot does not mount Btrfs as `/`                                                                                       |
| Physical media                        | Verified only against raw fixture images on QEMU AHCI                                                                                                                    |
| Crash matrix                          | QEMU/TCG with host-side process kills; no physical power-cut or hardware validation                                                                                      |
| Repair                                | Read-only `make btrfs-fsck BTRFS_FSCK_IMAGE=<image>` diagnostic; no repair path, and corrupt metadata is rejected and the image is left untouched                        |

---

## 16. References

- [Btrfs on-disk format](https://btrfs.readthedocs.io/en/latest/btrfs-dev.html)
- [Btrfs Wiki – Disk Format](https://btrfs.wiki.kernel.org/index.php/Disk_Format)
- `kernel/include/fs/btrfs.h`, `kernel/include/fs/btrfs_tree.h`,
  `kernel/include/fs/btrfs_journal.h`, `kernel/include/fs/btrfs_mutate.h`
- `kernel/fs/btrfs/btrfs.c`, `kernel/fs/btrfs/btrfs_tree.c`,
  `kernel/fs/btrfs/btrfs_trans.c`, `kernel/fs/btrfs/btrfs_alloc.c`,
  `kernel/fs/btrfs/btrfs_mutate.c`, `kernel/fs/btrfs/btrfs_data.c`,
  `kernel/fs/btrfs/btrfs_selftest.c`, `kernel/fs/btrfs/btrfs_trans_selftest.c`,
  `kernel/fs/btrfs/btrfs_mutate_selftest.c`,
  `kernel/fs/btrfs/btrfs_data_selftest.c`,
  `kernel/fs/btrfs/btrfs_crash_selftest.c`
- `scripts/shell/btrfs-test.sh`, `scripts/shell/btrfs-trans-test.sh`,
  `scripts/shell/btrfs-mutate-test.sh`, `scripts/shell/btrfs-data-test.sh`,
  `scripts/shell/storage-crash-test.sh`, `scripts/python/create-btrfs-fixture.py`

---

## 17. Revision History

| Date       | Changes                                                                                                                                                                                                                                                                                                                                                                                                                 |
| ---------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 2026-12-22 | F3 partial: raised the writable file cap to 16 MiB and added a persistent 12 MiB verification to `make btrfs-data-test`; extended the extent tree to record the static SYSTEM chunk's live chunk-tree block with a `TREE_BLOCK_REF` and one `BLOCK_GROUP_ITEM` per tracked chunk (SYSTEM and mixed), with per-chunk `used` cross-checks in `--verify-extents`. Whole-tree rebuild (A2b), shared-ref semantics, repair, snapshots, compression, and general `btrfs check` interoperability remain open. |
| 2026-12-15 | Added section 11: A3 extent-tree maintenance (root-item loading and lazy creation, `EXTENT_ITEM`/`METADATA_ITEM` records with inline refs, the mixed-chunk `BLOCK_GROUP_ITEM`, the self-consistent block planner, commit order, coverage checks, scope limits, and the host `--verify-extents` walk); renumbered the data, durability, evidence, limitations, references, and history sections and updated the overview |
| 2026-12-06 | Added section 13: the S4 durability matrix (test-only `NVTS4CTL` control block, crash hook before/after the COMMITTED header, interruption/corruption outcomes, and the recovery procedure) and the `make storage-crash-test` evidence; renumbered the later sections                                                                                                                                                   |
| 2026-12-05 | Added section 12: the S3 file data path (read-modify-write, 4 KiB block journaling, BLAKE2b `EXTENT_CSUM` items, checksum-tree pruning, commit order, truncate bounds, and the `make btrfs-data-test` evidence); updated the overview, limitations, and references                                                                                                                                                      |
| 2026-12-04 | Added section 10: S2 metadata mutation (rebuild algorithm, `NVTALLOC` allocator state block, items written, commit/rollback order, and the `make btrfs-mutate-test` evidence); updated the overview, limitations, and references                                                                                                                                                                                        |
| 2026-12-03 | Added section 9: the S1 block-level redo journal in the reserved first megabyte (header/entry layout, alternating slots, commit protocol, crash table, limits) and the `make btrfs-trans-test` evidence                                                                                                                                                                                                                 |
| 2026-12-02 | Rewritten for the real on-disk format: superblock at `0x10000`, system chunk array, 101-byte node header, 17-byte keys, 25-byte items, extent checksums, rejection rules, and S0 evidence                                                                                                                                                                                                                               |
| 2026-09-04 | Removed Phase 1 write support and block cache sections (now in ARCHITECTURE.md); added cross-references                                                                                                                                                                                                                                                                                                                 |
| 2026-09-02 | Initial Btrfs on-disk format documentation                                                                                                                                                                                                                                                                                                                                                                              |
