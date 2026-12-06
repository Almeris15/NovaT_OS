# Btrfs On-Disk Format (NovaT_OS Read Path, S1 Journal, S2 Mutation, S3 Data)

**Last Updated:** December 5, 2026

## Overview

NovaT_OS implements a **read-only Btrfs VFS subset** for S0, a separate
**block-level redo journal** for S1, **metadata tree mutation** for S2, and a
**bounded file data path** for S3. It reads filesystems created by standard
tooling; the structures below are the published on-disk layout
(`btrfs-dev-docs`, `trees.txt`, `chunks.txt`, `checksums.txt`), not a simplified
private format. The VFS read path does not mutate disk state; S1 commits raw block
images through a journal in Btrfs's reserved first megabyte (section 9); S2
rebuilds the metadata trees on images that carry a NovaT allocator block (section
10); S3 rewrites file data blocks with checksums and commits the checksum,
filesystem, and root trees through the same journal (section 11).

Supported configuration:

| Aspect                    | Supported                                                                        |
| ------------------------- | -------------------------------------------------------------------------------- |
| Devices                   | Exactly one (`num_devices == 1`, stripe `devid == 1`)                            |
| Profiles                  | Single copy only: no `DUP`/`RAID*` profile bits; mixed block groups are accepted |
| Sector / node / leaf size | 4096 bytes for all three                                                         |
| Checksum                  | `csum_type = 3` (BLAKE2b-256) for metadata and data                              |
| Compression               | None (`compression == 0`); compressed extents are rejected                       |
| Encryption                | None (`encryption == 0`)                                                         |
| Trees read                | Chunk, root, filesystem (5), checksum (7)                                        |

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

| Tree            | Object ID | Purpose                                                                       |
| --------------- | --------- | ----------------------------------------------------------------------------- |
| Chunk tree      | 3         | Validated at mount; the superblock's system chunk array supplies the mappings |
| Root tree       | 1         | `ROOT_ITEM` for the filesystem tree (5) and checksum tree (7)                 |
| Filesystem tree | 5         | Inodes, directory items, file extents                                         |
| Checksum tree   | 7         | `EXTENT_CSUM` items for data verification                                     |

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
0x22000  ...   16 entry slots, each 512-byte header + up to 4096-byte payload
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
0x10    4     entry_count (<= 16)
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
5. After the journal commit point, swap the FS-tree root, the root-tree root, and
   the superblock root pointer/generation.

A failure before the commit point aborts the journal, rolls the allocator back to
its pre-transaction snapshot, and leaves the mounted generation untouched.

### Allocator state block

Because the extent tree is not updated in S2, NovaT keeps its own allocation
record in one reserved block of the mixed chunk. The fixture generator writes it
at logical/physical `0x230000`; the kernel refuses a read-write mount when the
block is missing, so a standard `mkfs.btrfs` image stays read-only.

| Offset | Size  | Field                                                             |
| ------ | ----- | ----------------------------------------------------------------- |
| `0x00` | 8     | magic `NVTALLOC`                                                  |
| `0x08` | 4     | version (`1`)                                                     |
| `0x0C` | 4     | free-list count                                                   |
| `0x10` | 8     | allocation cursor (next free logical byte)                        |
| `0x18` | 8     | chunk start                                                       |
| `0x20` | 8     | chunk length                                                      |
| `0x28` | 8     | `next_inode`                                                      |
| `0x30` | 8     | `next_dir_index`                                                  |
| `0x38` | 8     | `bytes_used`                                                      |
| `0x40` | 32    | BLAKE2b-256 over the whole 4096-byte block with this field zeroed |
| `0x60` | 8×500 | free-block addresses (each entry is one 4096-byte block)          |

Allocation is append-only from the cursor. Freed blocks are queued in memory and
merged into the persisted free list only when the transaction commits, so a block
that the old generation still references is never handed out before the new tree
is durable. The free list is consulted first; the cursor is used only when it is
empty. Freeing a block outside the allocator's chunk is a no-op (it belongs to a
chunk the extent tree would own), and the state block itself is never freed.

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

S2 writes metadata only; S3 (section 11) adds file data writes, checksum-tree
pruning, and data-block checksums. The extent tree remains unupdated, so the
`NVTALLOC` block is still the allocation record.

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

## 11. Data Path (NovaT S3)

S3 makes file data durable on the same disposable writable images as S2. A write
is a bounded read-modify-write: `btrfs_data.c` reads the current file back through
the verified read path, merges the new bytes, and rewrites the whole file as
freshly allocated 4 KiB data blocks (at most 32, so 128 KiB per file). For each
block it:

1. allocates a logical block from the `NVTALLOC` allocator;
2. writes the 4 KiB block to the S1 journal at its mapped physical address;
3. hashes the block with BLAKE2b-256 and records an `EXTENT_CSUM` item keyed
   `(block_logical, EXTENT_CSUM, 4096)` with one 32-byte digest;
4. adds an `EXTENT_DATA` item keyed `(inode, EXTENT_DATA, file_offset)` with
   `type = FILE_EXTENT_REG`, `disk_bytenr = block_logical`,
   `disk_num_bytes = 4096`, and `num_bytes` set to the live bytes in that block.

The inode item's `generation`, `transid`, `size`, `nbytes`, and timestamps are
updated in the same transaction. `btrfs_mutate_commit()` rebuilds the filesystem
tree, rebuilds the checksum tree after pruning the ranges released by the
replaced data, updates both the FS and checksum `ROOT_ITEM`s, rebuilds the root
tree, and journals the superblock and allocator state. The journal COMMITTED
header is the commit point: a crash before it leaves the previous file intact, a
crash after it is replayed before the next mount. `fsync`/`sync` is a durability
barrier because every write commits synchronously.

Truncate reads the retained prefix, zero-fills the rest, and rewrites the file;
extending a file zero-fills the new bytes. The extent tree is still not updated,
so the `NVTALLOC` block remains the allocation record. Because the whole file is
rewritten from a static 128 KiB buffer, larger files are rejected.

### Verified behaviour

`make btrfs-data-test` boots one disposable `NOVATBTRFSDATA` fixture three times:

- boot 1 creates `/disk/s3data.bin`, writes and `fsync`s pattern A (8192 bytes),
  reads it back, then stages pattern B and stops exactly at the journal commit
  point; the host kills QEMU and verifies that the on-disk tree still describes A
  while the journal is COMMITTED;
- boot 2 replays B, appends pattern C (4096 bytes), truncates the file to 10240
  bytes, `fsync`s, remounts, and verifies B + C[:2048] plus the untouched fixture
  files;
- boot 3 proves the final content and checksums survive a cold boot.

The host independently resolves the file by name, reconstructs its extents,
verifies every data checksum against the checksum tree, compares the bytes, and
requires the allocator generation to advance.

## 12. Durability and Crash Recovery (NovaT S4)

S4 does not add a new on-disk structure. It defines how the S1 journal, S2
mutation path, and S3 data path behave under interruption and when media is
corrupt, and it adds a test-only control block outside the Btrfs format to select
a scenario and boot phase.

`make storage-crash-test` places a 24-byte `NVTS4CTL` record at offset `0x1F000`
(between the primary superblock and the journal, outside every chunk and outside
the journal): magic, version, scenario, phase, reserved. The kernel finds the fixture by scanning block devices
for that record, so the selector still works when the superblock is deliberately
corrupted. The crash hook in `btrfs_trans.c` writes and syncs every journal entry
and then halts the CPU either before or after the COMMITTED header; the host kills
QEMU and inspects the image.

| Injected failure | On-disk result | Recovery |
| ---------------- | -------------- | -------- |
| Interruption before the COMMITTED header | Entry payloads are durable but the previous header still names the last applied transaction | Replay ignores the incomplete transaction; the previous committed data survives |
| Interruption after the COMMITTED header | The transaction is durable and not yet applied | Mount replays all entries before reading any tree block |
| Torn newest header | The newest checksum no longer validates | Mount uses the previous applied commit and logs the fallback |
| Corrupt superblock | Superblock checksum fails before replay | Mount rejects the image; the device is not written |
| Corrupt metadata tree block | Node checksum or owner/level validation fails | Mount rejects the image; the device is not written |
| Corrupt data block | Data sector no longer matches its `EXTENT_CSUM` digest | The read fails and returns no bytes; unrelated files stay readable |

### Recovery procedure

1. Boot from the read-only loader media. Normal boot never mounts a data device
   as root; `mount <dev> /disk rw` is the only write path.
2. A committed journal is replayed before tree validation. A torn newest header
   falls back to the previous applied commit.
3. If the superblock, chunk tree, filesystem tree, or checksum tree fails
   validation, mount returns an error and leaves the device untouched. Capture
   the `[btrfs]` diagnostic and stop.
4. If a data checksum fails, do not use the returned bytes; the read reports the
   mismatch and other files remain accessible.
5. Freed blocks are not reused before the commit point, so an interrupted
   transaction preserves the previous generation.
6. There is no fsck or repair path. Copy the diagnostic output and image for
   offline analysis; do not mount a rejected image read-write.

The control block, crash hook, and scenario dispatch are test-only and are not
part of the on-disk format. Physical power loss and physical media remain
unverified; the matrix uses QEMU/TCG and a host-side process kill.

## 13. Verified Behaviour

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
disposable writable fixture, an independent host-side tree walk, and an
allocator/superblock generation check.

`make btrfs-data-test` is described in section 11: three boots over one disposable
writable fixture, an independent host-side data/checksum walk, and an
allocator/generation check.

`make storage-crash-test` is described in section 12: seven scenarios (three boots
for the durability cycle, two each for the pre-commit interruption, post-commit
replay, torn-header fallback, and corrupt data block, and one each for the corrupt
superblock and metadata tree) with a host-side image check between boots.

---

## 14. Limitations

| Aspect                                | Behaviour                                                                            |
| ------------------------------------- | ------------------------------------------------------------------------------------ |
| File data writes, truncate            | S3 rewrites the whole file from a 128 KiB buffer (32 data blocks); larger files are rejected |
| Extent tree                           | Not updated; the NovaT `NVTALLOC` block is the allocation record                     |
| Freed-data checksums                  | S3 prunes `EXTENT_CSUM` entries for replaced/unlinked data in the same transaction   |
| Writable mount                        | Requires the NovaT allocator block; standard `mkfs.btrfs` images mount read-only     |
| Compression (zlib/lzo/zstd)           | Rejected when an extent is compressed                                                |
| Multi-device, RAID, DUP               | Rejected at mount                                                                    |
| `BLOCK_GROUP_TREE`                    | Rejected at mount                                                                    |
| Snapshots, subvolumes, quotas, xattrs | Not implemented                                                                      |
| `..` resolution                       | Only the root directory can be revisited; parent links are not read                  |
| Mount point                           | Fixed VFS prefix (`/disk` by default); the normal boot does not mount Btrfs as `/`   |
| Physical media                        | Verified only against raw fixture images on QEMU AHCI                                |
| Crash matrix                          | QEMU/TCG with host-side process kills; no physical power-cut or hardware validation    |
| Repair                                | No fsck or repair path; corrupt metadata is rejected and the image is left untouched   |

---

## 15. References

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

## 16. Revision History

| Date       | Changes                                                                                                                                                                                                                          |
| ---------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 2026-12-06 | Added section 12: the S4 durability matrix (test-only `NVTS4CTL` control block, crash hook before/after the COMMITTED header, interruption/corruption outcomes, and the recovery procedure) and the `make storage-crash-test` evidence; renumbered the later sections |
| 2026-12-05 | Added section 11: the S3 file data path (read-modify-write, 4 KiB block journaling, BLAKE2b `EXTENT_CSUM` items, checksum-tree pruning, commit order, truncate bounds, and the `make btrfs-data-test` evidence); updated the overview, limitations, and references |
| 2026-12-04 | Added section 10: S2 metadata mutation (rebuild algorithm, `NVTALLOC` allocator state block, items written, commit/rollback order, and the `make btrfs-mutate-test` evidence); updated the overview, limitations, and references |
| 2026-12-03 | Added section 9: the S1 block-level redo journal in the reserved first megabyte (header/entry layout, alternating slots, commit protocol, crash table, limits) and the `make btrfs-trans-test` evidence                          |
| 2026-12-02 | Rewritten for the real on-disk format: superblock at `0x10000`, system chunk array, 101-byte node header, 17-byte keys, 25-byte items, extent checksums, rejection rules, and S0 evidence                                        |
| 2026-09-04 | Removed Phase 1 write support and block cache sections (now in ARCHITECTURE.md); added cross-references                                                                                                                          |
| 2026-09-02 | Initial Btrfs on-disk format documentation                                                                                                                                                                                       |
