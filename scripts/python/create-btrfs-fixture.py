#!/usr/bin/env python3
"""Create a deterministic Btrfs fixture for the S0 read-path test.

The image follows the published on-disk format (btrfs-dev-docs "trees.txt"):

  * superblock at 0x10000, BLAKE2b-256 checksums (csum_type 3)
  * one single-profile chunk mapping logical == physical at 0x100000
  * chunk tree, root tree, filesystem tree and checksum tree leaves
  * inline and regular file extents, a nested directory and a sparse file
  * the root tree holds ROOT_ITEMs for trees 5 (FS) and 7 (CSUM)

Variants inject one specific fault so the kernel gate can prove rejection:

  good        valid image
  bad-super   superblock checksum mismatch
  unsupported unsupported incompat feature (COMPRESS_ZSTD), valid checksum
  bad-node    filesystem-tree leaf checksum mismatch
  bad-data    big.bin payload byte flipped, data checksum mismatch
  journal     valid image plus two scratch blocks for the S1 journal gate
  mutable     valid image plus a NovaT allocator state block for S2 writes
"""

import argparse
import hashlib
import struct
import sys

SECTOR = 512
NODE_SIZE = 4096
HEADER_SIZE = 101
ITEM_SIZE = 25
KEY_PTR_SIZE = 33

SUPER_OFFSET = 0x10000
FSID = b"NOVATBTRFSFIX01".ljust(16, b"\x00")        # 16 bytes
CHUNK_UUID = b"NOVATBTRFCHUNK01".ljust(16, b"\x00")  # 16 bytes
DEV_UUID = b"NOVATBTRFSDEV01".ljust(16, b"\x00")     # 16 bytes

GENERATION = 1
INCOMPAT_MIXED_GROUPS = 1 << 2
INCOMPAT_EXTENDED_IREF = 1 << 6
INCOMPAT_SKINNY_METADATA = 1 << 8
INCOMPAT_COMPRESS_ZSTD = 1 << 4
INCOMPAT_MIXED_BACKREF = 1 << 0
SUPPORTED_INCOMPAT = (INCOMPAT_MIXED_BACKREF | INCOMPAT_MIXED_GROUPS |
                      INCOMPAT_EXTENDED_IREF | INCOMPAT_SKINNY_METADATA)

# Object ids
ROOT_TREE = 1
EXTENT_TREE = 2
CHUNK_TREE = 3
FS_TREE = 5
CSUM_TREE = 7
FIRST_CHUNK = 256
ROOT_DIR_INODE = 256

# Item types
INODE_ITEM = 1
DIR_ITEM = 84
EXTENT_DATA = 108
EXTENT_CSUM = 128
ROOT_ITEM = 132
EXTENT_ITEM = 168
METADATA_ITEM = 169
TREE_BLOCK_REF = 176
EXTENT_DATA_REF = 178
BLOCK_GROUP_ITEM = 192
CHUNK_ITEM = 228

FILE_EXTENT_INLINE = 0
FILE_EXTENT_REG = 1
FILE_EXTENT_PREALLOC = 2

FT_REG_FILE = 1
FT_DIR = 2

S_IFDIR = 0o040000
S_IFREG = 0o100000

CHUNK_START = 0x100000
HEADER_ALIGN = 0x1000

# Two block groups, as mkfs.btrfs --mixed lays them out: a small SYSTEM chunk
# that holds the chunk tree, and a DATA|METADATA chunk that holds the remaining
# trees and file data. Logical and physical addresses are identical so the
# fixture is easy to inspect.
SYS_CHUNK = 0x100000
SYS_CHUNK_LEN = 0x100000            # 1 MiB
MIXED_CHUNK = 0x200000
BLOCK_GROUP_SYSTEM = 1 << 1
BLOCK_GROUP_DATA_METADATA = (1 << 0) | (1 << 2)

CHUNK_TREE_BLOCK = SYS_CHUNK
ROOT_TREE_BLOCK = MIXED_CHUNK
FS_TREE_BLOCK = MIXED_CHUNK + 0x1000
CSUM_TREE_BLOCK = MIXED_CHUNK + 0x2000
BIG_DATA_START = MIXED_CHUNK + 0x10000
BIG_DATA_LEN = 3 * 4096
SPARSE_DATA_START = BIG_DATA_START + 0x4000
SPARSE_DATA_LEN = 4096
SPARSE_FILE_SIZE = 8192

HELLO_NAME = "hello.txt"
HELLO_CONTENT = b"NovaT btrfs fixture v1\n"
README_NAME = "readme.txt"
README_CONTENT = b"nested readme from the btrfs fixture\n"
BIG_NAME = "big.bin"
SPARSE_NAME = "sparse.bin"
DOCS_NAME = "docs"

# S1 journal fixture: two unreferenced 4 KiB blocks inside the mixed chunk and
# the reserved first-megabyte area where the NovaT redo journal lives.
SCRATCH_BLOCK_1 = MIXED_CHUNK + 0x80000
SCRATCH_BLOCK_2 = MIXED_CHUNK + 0x81000
JOURNAL_HEADER_A = 0x20000
JOURNAL_HEADER_B = 0x21000
JOURNAL_MAGIC = b"NVTJRNL1"
PATTERN_SEEDS = {"a": 0x11, "b": 0x5A, "c": 0xC3}
JOURNAL_STATES = {0: "none", 1: "committed", 2: "applied"}

# S2 writable fixture: the NovaT allocator state block lives inside the mixed
# chunk and the first allocation comes from the free area above the fixture's
# trees and data. The kernel refuses a writable mount without this block.
ALLOC_STATE_OFFSET = MIXED_CHUNK + 0x30000
ALLOC_CURSOR = MIXED_CHUNK + 0x40000
ALLOC_MAGIC = b"NVTALLOC"
ALLOC_VERSION = 2
ALLOC_MAX_FREE = 500
ALLOC_NEXT_INODE = 300
ALLOC_NEXT_DIR_INDEX = 2

# Known inode numbers.
INO_HELLO = 257
INO_DOCS = 258
INO_BIG = 259
INO_README = 260
INO_SPARSE = 261

# Directory key offsets use crc32c(~1, name), as btrfs does. The kernel scans
# DIR_ITEMs by objectid/type and compares names, but keeping the real hash makes
# the fixture usable with btrfs-progs inspection too.
_CRC32C_TABLE = []
for _i in range(256):
    _c = _i
    for _ in range(8):
        _c = (_c >> 1) ^ (0x82F63B78 if (_c & 1) else 0)
    _CRC32C_TABLE.append(_c)


def crc32c(data: bytes, crc: int = 0xFFFFFFFE) -> int:
    for byte in data:
        crc = _CRC32C_TABLE[(crc ^ byte) & 0xFF] ^ (crc >> 8)
    return crc & 0xFFFFFFFF


def name_hash(name: str) -> int:
    return crc32c(name.encode())


def key_pack(key):
    objectid, item_type, offset = key
    return struct.pack("<QBQ", objectid, item_type, offset)


def blake2b256(data: bytes) -> bytes:
    return hashlib.blake2b(data, digest_size=32).digest()


def scratch_fill(seed: int) -> bytes:
    """Pattern the kernel self-test writes and checks (S1 journal fixture)."""
    return bytes(((i * 37 + seed) & 0xFF) for i in range(NODE_SIZE))


def make_node(logical: int, owner: int, level: int, entries) -> bytes:
    """entries: leaf -> [(key, payload)]; internal -> [(key, child, gen)]"""
    block = bytearray(NODE_SIZE)
    block[0x20:0x30] = FSID
    struct.pack_into("<Q", block, 0x30, logical)
    struct.pack_into("<Q", block, 0x38, 0)
    block[0x40:0x50] = CHUNK_UUID
    struct.pack_into("<Q", block, 0x50, GENERATION)
    struct.pack_into("<Q", block, 0x58, owner)
    struct.pack_into("<I", block, 0x60, len(entries))
    block[0x64] = level

    if level == 0:
        entries = sorted(entries, key=lambda entry: entry[0])
        data_end = NODE_SIZE
        for index, (key, payload) in enumerate(entries):
            data_end -= len(payload)
            at = HEADER_SIZE + index * ITEM_SIZE
            block[at:at + 17] = key_pack(key)
            struct.pack_into("<I", block, at + 17, data_end - HEADER_SIZE)
            struct.pack_into("<I", block, at + 21, len(payload))
            block[data_end:data_end + len(payload)] = payload
    else:
        entries = sorted(entries, key=lambda entry: entry[0])
        for index, (key, child, gen) in enumerate(entries):
            at = HEADER_SIZE + index * KEY_PTR_SIZE
            block[at:at + 17] = key_pack(key)
            struct.pack_into("<Q", block, at + 17, child)
            struct.pack_into("<Q", block, at + 25, gen)

    block[0:32] = b"\x00" * 32
    block[0:32] = blake2b256(bytes(block[32:]))
    return bytes(block)


def inode_item(size: int, mode: int, nlink: int = 1) -> bytes:
    item = bytearray(160)
    struct.pack_into("<Q", item, 0x00, GENERATION)   # generation
    struct.pack_into("<Q", item, 0x08, GENERATION)   # transid
    struct.pack_into("<Q", item, 0x10, size)
    struct.pack_into("<Q", item, 0x18, size)         # nbytes
    struct.pack_into("<I", item, 0x28, nlink)
    struct.pack_into("<I", item, 0x2C, 0)            # uid
    struct.pack_into("<I", item, 0x30, 0)            # gid
    struct.pack_into("<I", item, 0x34, mode)
    return bytes(item)


def dir_item(child_ino: int, name: str, file_type: int) -> bytes:
    encoded = name.encode()
    item = bytearray(30 + len(encoded))
    item[0:17] = key_pack((child_ino, INODE_ITEM, 0))
    struct.pack_into("<Q", item, 17, GENERATION)
    struct.pack_into("<H", item, 25, 0)              # data_len
    struct.pack_into("<H", item, 27, len(encoded))   # name_len
    item[29] = file_type
    item[30:] = encoded
    return bytes(item)


def inline_extent(data: bytes) -> bytes:
    item = bytearray(53 + len(data))
    struct.pack_into("<Q", item, 0x00, GENERATION)
    struct.pack_into("<Q", item, 0x08, len(data))    # ram_bytes
    item[0x10] = 0                                   # compression
    item[0x11] = 0                                   # encryption
    struct.pack_into("<H", item, 0x12, 0)            # other_encoding
    item[0x14] = FILE_EXTENT_INLINE
    struct.pack_into("<Q", item, 0x15, 0)            # disk_bytenr
    struct.pack_into("<Q", item, 0x1D, 0)            # disk_num_bytes
    struct.pack_into("<Q", item, 0x25, 0)            # offset
    struct.pack_into("<Q", item, 0x2D, len(data))    # num_bytes
    item[53:] = data
    return bytes(item)


def regular_extent(disk_bytenr: int, length: int, logical_offset: int = 0) -> bytes:
    item = bytearray(53)
    struct.pack_into("<Q", item, 0x00, GENERATION)
    struct.pack_into("<Q", item, 0x08, length)       # ram_bytes
    item[0x10] = 0
    item[0x11] = 0
    struct.pack_into("<H", item, 0x12, 0)
    item[0x14] = FILE_EXTENT_REG
    struct.pack_into("<Q", item, 0x15, disk_bytenr)
    struct.pack_into("<Q", item, 0x1D, length)       # disk_num_bytes
    struct.pack_into("<Q", item, 0x25, 0)            # offset inside extent
    struct.pack_into("<Q", item, 0x2D, length)       # num_bytes
    return bytes(item)


def root_item(bytenr: int, root_dirid: int, level: int = 0) -> bytes:
    item = bytearray(439)
    struct.pack_into("<Q", item, 160, GENERATION)   # generation
    struct.pack_into("<Q", item, 168, root_dirid)
    struct.pack_into("<Q", item, 176, bytenr)
    struct.pack_into("<I", item, 216, 1)             # refs
    item[237] = 0                                    # drop_level
    item[238] = level
    struct.pack_into("<Q", item, 239, GENERATION)    # generation_v2
    return bytes(item)


def chunk_item(chunk_start: int, chunk_length: int, chunk_type: int) -> bytes:
    item = bytearray(48 + 32)
    struct.pack_into("<Q", item, 0x00, chunk_length)
    struct.pack_into("<Q", item, 0x08, EXTENT_TREE)  # owner
    struct.pack_into("<Q", item, 0x10, 65536)        # stripe_len
    struct.pack_into("<Q", item, 0x18, chunk_type)   # block group flags
    struct.pack_into("<I", item, 0x20, 4096)         # io_align
    struct.pack_into("<I", item, 0x24, 4096)         # io_width
    struct.pack_into("<I", item, 0x28, 4096)         # sector_size
    struct.pack_into("<H", item, 0x2C, 1)            # num_stripes
    struct.pack_into("<H", item, 0x2E, 0)            # sub_stripes
    struct.pack_into("<Q", item, 0x30, 1)            # devid
    struct.pack_into("<Q", item, 0x38, chunk_start)  # physical offset
    item[0x40:0x50] = DEV_UUID
    return bytes(item)


def alloc_state_block(cursor: int, chunk_logical: int, chunk_length: int,
                      next_inode: int, next_dir_index: int,
                      bytes_used: int, version: int = ALLOC_VERSION) -> bytes:
    block = bytearray(NODE_SIZE)
    block[0x00:0x08] = ALLOC_MAGIC
    struct.pack_into("<I", block, 0x08, version)
    struct.pack_into("<I", block, 0x0C, 0)              # free_count
    struct.pack_into("<Q", block, 0x10, cursor)
    struct.pack_into("<Q", block, 0x18, chunk_logical)
    struct.pack_into("<Q", block, 0x20, chunk_length)
    struct.pack_into("<Q", block, 0x28, next_inode)
    struct.pack_into("<Q", block, 0x30, next_dir_index)
    struct.pack_into("<Q", block, 0x38, bytes_used)
    block[0x40:0x60] = b"\x00" * 32
    block[0x40:0x60] = blake2b256(bytes(block))
    return bytes(block)


def build_superblock(total_bytes: int, bytes_used: int, label: str,
                     incompat: int) -> bytes:
    raw = bytearray(4096)
    raw[0x20:0x30] = FSID
    struct.pack_into("<Q", raw, 0x30, SUPER_OFFSET)   # bytenr
    struct.pack_into("<Q", raw, 0x38, 0)              # flags
    raw[0x40:0x48] = b"_BHRfS_M"
    struct.pack_into("<Q", raw, 0x48, GENERATION)
    struct.pack_into("<Q", raw, 0x50, ROOT_TREE_BLOCK)
    struct.pack_into("<Q", raw, 0x58, CHUNK_TREE_BLOCK)
    struct.pack_into("<Q", raw, 0x60, 0)              # log_root
    struct.pack_into("<Q", raw, 0x68, 0)              # log_root_transid
    struct.pack_into("<Q", raw, 0x70, total_bytes)
    struct.pack_into("<Q", raw, 0x78, bytes_used)
    struct.pack_into("<Q", raw, 0x80, ROOT_DIR_INODE)
    struct.pack_into("<Q", raw, 0x88, 1)              # num_devices
    struct.pack_into("<I", raw, 0x90, 4096)           # sectorsize
    struct.pack_into("<I", raw, 0x94, NODE_SIZE)      # nodesize
    struct.pack_into("<I", raw, 0x98, NODE_SIZE)      # leafsize
    struct.pack_into("<I", raw, 0x9C, 4096)           # stripesize
    sys_entries = [
        (SYS_CHUNK, SYS_CHUNK_LEN, BLOCK_GROUP_SYSTEM),
        (MIXED_CHUNK, total_bytes - MIXED_CHUNK, BLOCK_GROUP_DATA_METADATA),
    ]
    sys_entry = b"".join(
        key_pack((FIRST_CHUNK, CHUNK_ITEM, start)) + chunk_item(start, length, ctype)
        for start, length, ctype in sys_entries
    )
    struct.pack_into("<I", raw, 0xA0, len(sys_entry))
    struct.pack_into("<Q", raw, 0xA4, GENERATION)     # chunk_root_generation
    struct.pack_into("<Q", raw, 0xAC, 0)              # compat_flags
    struct.pack_into("<Q", raw, 0xB4, 0)              # compat_ro_flags
    struct.pack_into("<Q", raw, 0xBC, incompat)
    struct.pack_into("<H", raw, 0xC4, 3)              # csum_type BLAKE2b
    raw[0xC6] = 0                                     # root_level
    raw[0xC7] = 0                                     # chunk_root_level
    raw[0xC8] = 0                                     # log_root_level

    dev = 0xC9
    struct.pack_into("<Q", raw, dev + 0x00, 1)        # devid
    struct.pack_into("<Q", raw, dev + 0x08, total_bytes)
    struct.pack_into("<Q", raw, dev + 0x10, bytes_used)
    struct.pack_into("<I", raw, dev + 0x18, 4096)     # io_align
    struct.pack_into("<I", raw, dev + 0x1C, 4096)     # io_width
    struct.pack_into("<I", raw, dev + 0x20, 4096)     # sector_size
    struct.pack_into("<Q", raw, dev + 0x24, 0)        # type
    struct.pack_into("<Q", raw, dev + 0x2C, GENERATION)
    struct.pack_into("<Q", raw, dev + 0x34, 0)        # start_offset
    struct.pack_into("<I", raw, dev + 0x3C, 0)        # dev_group
    raw[dev + 0x40] = 0                               # seek_speed
    raw[dev + 0x41] = 0                               # bandwidth
    raw[dev + 0x42:dev + 0x52] = DEV_UUID
    raw[dev + 0x52:dev + 0x62] = FSID

    raw[0x12B:0x12B + 256] = label.encode().ljust(256, b"\x00")[:256]
    struct.pack_into("<Q", raw, 0x22B, 0)             # cache_generation
    struct.pack_into("<Q", raw, 0x233, 0)             # uuid_tree_generation
    raw[0x23B:0x24B] = b"\x00" * 16                   # metadata_uuid
    struct.pack_into("<Q", raw, 0x24B, 0)             # nr_global_roots
    raw[0x32B:0x32B + len(sys_entry)] = sys_entry

    raw[0:32] = b"\x00" * 32
    raw[0:32] = blake2b256(bytes(raw[32:]))
    return bytes(raw)


def build_image(path: str, size_mb: int, label: str, variant: str,
                alloc_version: int = ALLOC_VERSION) -> None:
    total_bytes = size_mb * 1024 * 1024
    if total_bytes <= MIXED_CHUNK + 0x100000:
        raise SystemExit("fixture is too small")

    incompat = SUPPORTED_INCOMPAT
    if variant == "unsupported":
        incompat |= INCOMPAT_COMPRESS_ZSTD

    big_data = bytes(((i * 7 + 3) & 0xFF) for i in range(BIG_DATA_LEN))
    sparse_data = bytes(((i * 11 + 5) & 0xFF) for i in range(SPARSE_DATA_LEN))

    chunk_leaf = make_node(CHUNK_TREE_BLOCK, CHUNK_TREE, 0, [
        ((FIRST_CHUNK, CHUNK_ITEM, SYS_CHUNK),
         chunk_item(SYS_CHUNK, SYS_CHUNK_LEN, BLOCK_GROUP_SYSTEM)),
        ((FIRST_CHUNK, CHUNK_ITEM, MIXED_CHUNK),
         chunk_item(MIXED_CHUNK, total_bytes - MIXED_CHUNK,
                    BLOCK_GROUP_DATA_METADATA)),
    ])

    root_leaf = make_node(ROOT_TREE_BLOCK, ROOT_TREE, 0, [
        ((FS_TREE, ROOT_ITEM, 0), root_item(FS_TREE_BLOCK, ROOT_DIR_INODE)),
        ((CSUM_TREE, ROOT_ITEM, 0), root_item(CSUM_TREE_BLOCK, 0)),
    ])

    fs_entries = [
        ((ROOT_DIR_INODE, INODE_ITEM, 0), inode_item(0, S_IFDIR | 0o755)),
        ((ROOT_DIR_INODE, DIR_ITEM, name_hash(HELLO_NAME)),
         dir_item(INO_HELLO, HELLO_NAME, FT_REG_FILE)),
        ((ROOT_DIR_INODE, DIR_ITEM, name_hash(DOCS_NAME)),
         dir_item(INO_DOCS, DOCS_NAME, FT_DIR)),
        ((ROOT_DIR_INODE, DIR_ITEM, name_hash(BIG_NAME)),
         dir_item(INO_BIG, BIG_NAME, FT_REG_FILE)),
        ((ROOT_DIR_INODE, DIR_ITEM, name_hash(SPARSE_NAME)),
         dir_item(INO_SPARSE, SPARSE_NAME, FT_REG_FILE)),
        ((INO_HELLO, INODE_ITEM, 0),
         inode_item(len(HELLO_CONTENT), S_IFREG | 0o644)),
        ((INO_HELLO, EXTENT_DATA, 0), inline_extent(HELLO_CONTENT)),
        ((INO_DOCS, INODE_ITEM, 0), inode_item(0, S_IFDIR | 0o755)),
        ((INO_DOCS, DIR_ITEM, name_hash(README_NAME)),
         dir_item(INO_README, README_NAME, FT_REG_FILE)),
        ((INO_README, INODE_ITEM, 0),
         inode_item(len(README_CONTENT), S_IFREG | 0o644)),
        ((INO_README, EXTENT_DATA, 0), inline_extent(README_CONTENT)),
        ((INO_BIG, INODE_ITEM, 0), inode_item(BIG_DATA_LEN, S_IFREG | 0o644)),
        ((INO_BIG, EXTENT_DATA, 0), regular_extent(BIG_DATA_START, BIG_DATA_LEN)),
        ((INO_SPARSE, INODE_ITEM, 0), inode_item(SPARSE_FILE_SIZE, S_IFREG | 0o644)),
        ((INO_SPARSE, EXTENT_DATA, 0),
         regular_extent(SPARSE_DATA_START, SPARSE_DATA_LEN)),
    ]
    fs_leaf = make_node(FS_TREE_BLOCK, FS_TREE, 0, fs_entries)

    big_csum = b"".join(blake2b256(big_data[i:i + 4096])
                        for i in range(0, BIG_DATA_LEN, 4096))
    sparse_csum = blake2b256(sparse_data[:SPARSE_DATA_LEN])
    csum_leaf = make_node(CSUM_TREE_BLOCK, CSUM_TREE, 0, [
        ((BIG_DATA_START, EXTENT_CSUM, BIG_DATA_LEN), big_csum),
        ((SPARSE_DATA_START, EXTENT_CSUM, SPARSE_DATA_LEN), sparse_csum),
    ])

    superblock = bytearray(build_superblock(
        total_bytes,
        bytes_used=0x4000 + BIG_DATA_LEN + SPARSE_DATA_LEN,
        label=label,
        incompat=incompat,
    ))

    blocks = {
        CHUNK_TREE_BLOCK: chunk_leaf,
        ROOT_TREE_BLOCK: root_leaf,
        FS_TREE_BLOCK: fs_leaf,
        CSUM_TREE_BLOCK: csum_leaf,
        BIG_DATA_START: big_data,
        SPARSE_DATA_START: sparse_data,
    }

    if variant == "bad-super":
        # Corrupt a superblock body byte without recomputing the checksum.
        superblock[0x70] ^= 0xFF
    elif variant == "bad-node":
        leaf = bytearray(fs_leaf)
        leaf[2000] ^= 0xFF  # free space inside the leaf body
        blocks[FS_TREE_BLOCK] = bytes(leaf)
    elif variant == "bad-data":
        data = bytearray(big_data)
        data[100] ^= 0xFF
        blocks[BIG_DATA_START] = bytes(data)
    elif variant == "journal":
        blocks[SCRATCH_BLOCK_1] = scratch_fill(PATTERN_SEEDS["a"])
        blocks[SCRATCH_BLOCK_2] = scratch_fill(PATTERN_SEEDS["a"])
    elif variant == "mutable":
        # S2 writable image: the NovaT allocator state block is a normal block
        # inside the mixed chunk. The kernel refuses a read-write mount when it
        # is missing, so standard mkfs images stay read-only.
        blocks[ALLOC_STATE_OFFSET] = alloc_state_block(
            ALLOC_CURSOR,
            MIXED_CHUNK,
            total_bytes - MIXED_CHUNK,
            ALLOC_NEXT_INODE,
            ALLOC_NEXT_DIR_INDEX,
            0x4000 + BIG_DATA_LEN + SPARSE_DATA_LEN,
            alloc_version,
        )

    with open(path, "wb") as image:
        image.truncate(total_bytes)
        image.seek(SUPER_OFFSET)
        image.write(superblock)
        for offset, data in blocks.items():
            image.seek(offset)
            image.write(data)


def verify_alloc_state(path: str, min_generation: int = 0,
                       require_commit: bool = False) -> int:
    """Validate the S2 allocator state block and optionally the commit state."""
    with open(path, "rb") as image:
        image.seek(SUPER_OFFSET)
        raw = image.read(4096)
        if len(raw) != 4096 or raw[0x40:0x48] != b"_BHRfS_M":
            print("[fixture] bad superblock while checking the allocator",
                  file=sys.stderr)
            return 1
        if blake2b256(raw[32:]) != raw[0:32]:
            print("[fixture] superblock checksum is invalid after mutation",
                  file=sys.stderr)
            return 1
        generation = struct.unpack_from("<Q", raw, 0x48)[0]
        root = struct.unpack_from("<Q", raw, 0x50)[0]

        image.seek(ALLOC_STATE_OFFSET)
        block = bytearray(image.read(NODE_SIZE))
        if len(block) != NODE_SIZE or block[0:8] != ALLOC_MAGIC:
            print("[fixture] allocator state block is missing", file=sys.stderr)
            return 1
        stored = bytes(block[0x40:0x60])
        block[0x40:0x60] = b"\x00" * 32
        if blake2b256(bytes(block)) != stored:
            print("[fixture] allocator state checksum is invalid",
                  file=sys.stderr)
            return 1
        version, free_count = struct.unpack_from("<II", block, 0x08)
        cursor = struct.unpack_from("<Q", block, 0x10)[0]
        next_inode = struct.unpack_from("<Q", block, 0x28)[0]
        next_index = struct.unpack_from("<Q", block, 0x30)[0]
        if version != ALLOC_VERSION or free_count > ALLOC_MAX_FREE:
            print("[fixture] allocator state header is invalid", file=sys.stderr)
            return 1

    if generation < min_generation:
        print(f"[fixture] generation {generation} is below {min_generation}",
              file=sys.stderr)
        return 1
    if require_commit:
        if generation <= GENERATION:
            print("[fixture] the filesystem generation did not advance",
                  file=sys.stderr)
            return 1
    print(f"[fixture] allocator OK: generation={generation} root=0x{root:x} "
          f"cursor=0x{cursor:x} free={free_count} next_inode={next_inode} "
          f"next_dir_index={next_index}")
    return 0


def exhaust_allocator(path: str) -> int:
    """Move a valid mutable fixture's append cursor to the end of its chunk."""
    with open(path, "r+b") as image:
        image.seek(ALLOC_STATE_OFFSET)
        block = bytearray(image.read(NODE_SIZE))
        if len(block) != NODE_SIZE or block[:8] != ALLOC_MAGIC:
            print("[fixture] allocator state is missing", file=sys.stderr)
            return 1
        version = struct.unpack_from("<I", block, 8)[0]
        if version != ALLOC_VERSION:
            print("[fixture] unsupported allocator version", file=sys.stderr)
            return 1
        chunk_logical, chunk_length = struct.unpack_from("<QQ", block, 0x18)
        end = chunk_logical + chunk_length
        if end % NODE_SIZE != 0:
            print("[fixture] allocator chunk end is unaligned", file=sys.stderr)
            return 1
        struct.pack_into("<I", block, 0x0C, 0)
        block[0x60:] = b"\x00" * (len(block) - 0x60)
        struct.pack_into("<Q", block, 0x10, end)
        block[0x40:0x60] = b"\x00" * 32
        block[0x40:0x60] = blake2b256(block)
        image.seek(ALLOC_STATE_OFFSET)
        image.write(block)
    if verify_alloc_state(path) != 0:
        return 1
    print(f"[fixture] allocator exhausted: cursor=0x{end:x}")
    return 0


def read_tree_node(image, logical: int) -> bytes:
    image.seek(logical)
    node = image.read(NODE_SIZE)
    if len(node) != NODE_SIZE:
        raise ValueError(f"missing node at 0x{logical:x}")
    if blake2b256(node[32:]) != node[0:32]:
        raise ValueError(f"node checksum mismatch at 0x{logical:x}")
    if struct.unpack_from("<Q", node, 0x30)[0] != logical:
        raise ValueError(f"node bytenr mismatch at 0x{logical:x}")
    return node


def walk_tree_leaves(image, root: int, level: int):
    if level == 0:
        yield read_tree_node(image, root)
        return
    node = read_tree_node(image, root)
    nritems = struct.unpack_from("<I", node, 0x60)[0]
    for index in range(nritems):
        at = HEADER_SIZE + index * KEY_PTR_SIZE
        child = struct.unpack_from("<Q", node, at + 17)[0]
        yield from walk_tree_leaves(image, child, level - 1)


def walk_tree_blocks(image, root: int, level: int):
    """Yield (bytenr, level, owner) for every block of one tree."""
    node = read_tree_node(image, root)
    owner = struct.unpack_from("<Q", node, 0x58)[0]
    actual_level = node[0x64]
    if actual_level != level:
        raise ValueError(
            f"node 0x{root:x} has level {actual_level}, expected {level}")
    yield root, level, owner
    if level == 0:
        return
    nritems = struct.unpack_from("<I", node, 0x60)[0]
    for index in range(nritems):
        at = HEADER_SIZE + index * KEY_PTR_SIZE
        child = struct.unpack_from("<Q", node, at + 17)[0]
        yield from walk_tree_blocks(image, child, level - 1)


def leaf_items(node: bytes):
    nritems = struct.unpack_from("<I", node, 0x60)[0]
    for index in range(nritems):
        at = HEADER_SIZE + index * ITEM_SIZE
        key = struct.unpack_from("<QBQ", node, at)
        offset = struct.unpack_from("<I", node, at + 17)[0]
        size = struct.unpack_from("<I", node, at + 21)[0]
        start = HEADER_SIZE + offset
        yield key, node[start:start + size]


BLOCK_GROUP_DATA = 1 << 0
BLOCK_GROUP_METADATA = 1 << 2
FIRST_CHUNK_TREE = 256


def read_alloc_ranges(image):
    """Return (chunk_logical, chunk_length, cursor, [(start, end)])."""
    image.seek(ALLOC_STATE_OFFSET)
    block = image.read(NODE_SIZE)
    if len(block) != NODE_SIZE or block[:8] != ALLOC_MAGIC:
        raise ValueError("allocator state block is missing")
    if struct.unpack_from("<I", block, 8)[0] != ALLOC_VERSION:
        raise ValueError("allocator state version is not supported")
    free_count = struct.unpack_from("<I", block, 0x0C)[0]
    cursor, chunk_logical, chunk_length = struct.unpack_from("<QQQ", block, 0x10)
    ranges = []
    for index in range(free_count):
        start, blocks = struct.unpack_from("<QQ", block, 0x60 + index * 16)
        ranges.append((start, start + blocks * NODE_SIZE))
    return chunk_logical, chunk_length, cursor, ranges


def verify_extent_tree(path: str, require_block_group: bool = True) -> int:
    """Independently walk the extent tree and cross-check it with the trees."""
    try:
        with open(path, "rb") as image:
            image.seek(SUPER_OFFSET)
            raw = image.read(4096)
            if len(raw) != 4096 or raw[0x40:0x48] != b"_BHRfS_M":
                raise ValueError("bad superblock")
            if blake2b256(raw[32:]) != raw[0:32]:
                raise ValueError("superblock checksum mismatch")
            root = struct.unpack_from("<Q", raw, 0x50)[0]
            root_level = raw[0xC6]
            chunk_root = struct.unpack_from("<Q", raw, 0x58)[0]
            chunk_root_level = raw[0xC7]

            chunk_logical, chunk_length, cursor, free_ranges = \
                read_alloc_ranges(image)
            chunk_end = chunk_logical + chunk_length

            roots = {}
            for tree in (FS_TREE, CSUM_TREE, EXTENT_TREE):
                item = find_root_item(image, root, root_level, tree)
                if item is None or len(item) < 239:
                    raise ValueError(f"root item for tree {tree} is missing")
                roots[tree] = (struct.unpack_from("<Q", item, 176)[0],
                               item[238])

            # Every block reachable from the new superblock, including the
            # static chunk-tree blocks in the SYSTEM chunk.
            live = {}
            for tree in (ROOT_TREE, FS_TREE, CSUM_TREE, EXTENT_TREE,
                         CHUNK_TREE):
                if tree == ROOT_TREE:
                    tree_root, level = root, root_level
                elif tree == CHUNK_TREE:
                    tree_root, level = chunk_root, chunk_root_level
                else:
                    tree_root, level = roots[tree]
                for bytenr, block_level, owner in walk_tree_blocks(
                        image, tree_root, level):
                    if owner != tree:
                        raise ValueError(
                            f"block 0x{bytenr:x} is owned by {owner}, "
                            f"expected {tree}")
                    if bytenr in live:
                        raise ValueError(f"tree block 0x{bytenr:x} is shared")
                    live[bytenr] = (block_level, tree)

            # Regular data extents referenced by the filesystem tree.
            fs_root, fs_level = roots[FS_TREE]
            data_refs = {}
            for leaf in walk_tree_leaves(image, fs_root, fs_level):
                for key, payload in leaf_items(leaf):
                    if key[1] != EXTENT_DATA or len(payload) < 53:
                        continue
                    extent_type = payload[0x14]
                    if extent_type not in (FILE_EXTENT_REG,
                                           FILE_EXTENT_PREALLOC):
                        continue
                    disk_bytenr, disk_num_bytes = struct.unpack_from(
                        "<QQ", payload, 0x15)
                    if disk_bytenr == 0 or disk_num_bytes == 0:
                        continue
                    if not (chunk_logical <= disk_bytenr and
                            disk_bytenr + disk_num_bytes <= chunk_end):
                        continue
                    data_refs.setdefault((disk_bytenr, disk_num_bytes),
                                         set()).add((key[0], key[2]))

            ext_root, ext_level = roots[EXTENT_TREE]
            metadata = {}
            data = {}
            groups = []
            for leaf in walk_tree_leaves(image, ext_root, ext_level):
                for key, payload in leaf_items(leaf):
                    bytenr, item_type, offset = key
                    if item_type == METADATA_ITEM:
                        if len(payload) < 33:
                            raise ValueError("truncated metadata item")
                        refs, _, flags = struct.unpack_from("<QQQ", payload, 0)
                        if flags != 2:
                            raise ValueError(
                                f"metadata item 0x{bytenr:x} has flags {flags}")
                        if refs != 1:
                            raise ValueError(
                                f"metadata item 0x{bytenr:x} has {refs} refs")
                        if payload[24] != TREE_BLOCK_REF:
                            raise ValueError(
                                f"metadata item 0x{bytenr:x} has ref type "
                                f"{payload[24]}")
                        owner = struct.unpack_from("<Q", payload, 25)[0]
                        if bytenr in metadata or bytenr in data:
                            raise ValueError(
                                f"duplicate extent item at 0x{bytenr:x}")
                        metadata[bytenr] = (offset, owner)
                    elif item_type == EXTENT_ITEM:
                        if len(payload) < 61:
                            raise ValueError("truncated extent item")
                        refs, _, flags = struct.unpack_from("<QQQ", payload, 0)
                        if flags != 1:
                            raise ValueError(
                                f"data extent 0x{bytenr:x} has flags {flags}")
                        if refs != 1:
                            raise ValueError(
                                f"data extent 0x{bytenr:x} has {refs} refs")
                        if payload[24] != EXTENT_DATA_REF:
                            raise ValueError(
                                f"data extent 0x{bytenr:x} has ref type "
                                f"{payload[24]}")
                        ref_root, ref_inode, ref_offset, ref_count = \
                            struct.unpack_from("<QQQI", payload, 33)
                        if bytenr in metadata or (bytenr, offset) in data:
                            raise ValueError(
                                f"duplicate extent item at 0x{bytenr:x}")
                        data[(bytenr, offset)] = (ref_root, ref_inode,
                                                  ref_offset, ref_count)
                    elif item_type == BLOCK_GROUP_ITEM:
                        if len(payload) < 24:
                            raise ValueError("truncated block group item")
                        used, chunk_objectid, flags = struct.unpack_from(
                            "<QQQ", payload, 0)
                        groups.append((bytenr, offset, used, chunk_objectid,
                                       flags))
                    else:
                        raise ValueError(
                            f"unexpected extent tree item type {item_type}")

            if require_block_group:
                if len(groups) != 2:
                    raise ValueError(
                        f"expected two block group items, found {len(groups)}")
                system_groups = [g for g in groups
                                 if g[4] & BLOCK_GROUP_SYSTEM]
                mixed_groups = [g for g in groups
                                if not (g[4] & BLOCK_GROUP_SYSTEM)]
                if len(system_groups) != 1 or len(mixed_groups) != 1:
                    raise ValueError(
                        "expected one SYSTEM and one mixed block group")
                bg_start, bg_length, bg_used, bg_objectid, bg_flags = \
                    mixed_groups[0]
                if bg_start != chunk_logical or bg_length != chunk_length:
                    raise ValueError(
                        f"block group 0x{bg_start:x}+0x{bg_length:x} does not "
                        f"match the allocator chunk")
                if bg_objectid != FIRST_CHUNK_TREE:
                    raise ValueError(
                        f"block group chunk_objectid is {bg_objectid}")
                if (bg_flags & (BLOCK_GROUP_DATA | BLOCK_GROUP_METADATA)) != \
                        (BLOCK_GROUP_DATA | BLOCK_GROUP_METADATA):
                    raise ValueError(
                        f"block group flags 0x{bg_flags:x} are not mixed")
                sys_start, sys_length, _, sys_objectid, sys_flags = \
                    system_groups[0]
                if sys_start != SYS_CHUNK or sys_length != SYS_CHUNK_LEN:
                    raise ValueError(
                        f"SYSTEM block group 0x{sys_start:x}+0x{sys_length:x} "
                        f"does not match the static chunk")
                if sys_objectid != FIRST_CHUNK_TREE:
                    raise ValueError(
                        f"SYSTEM block group chunk_objectid is {sys_objectid}")
                if sys_flags & (BLOCK_GROUP_DATA | BLOCK_GROUP_METADATA):
                    raise ValueError(
                        f"SYSTEM block group flags 0x{sys_flags:x} are not "
                        f"system-only")
            elif groups:
                raise ValueError("image carries a block group item")

            def tracked_group(bytenr: int, length: int):
                for group in groups:
                    start, group_len = group[0], group[1]
                    if start <= bytenr and bytenr + length <= start + group_len:
                        return group
                return None

            # Metadata items must describe exactly the live tree blocks in the
            # tracked chunks (SYSTEM chunk tree plus the mixed allocator chunk).
            for bytenr, (level, owner) in metadata.items():
                group = tracked_group(bytenr, NODE_SIZE)
                if group is None:
                    raise ValueError(
                        f"metadata item 0x{bytenr:x} is outside tracked chunks")
                if bytenr not in live:
                    raise ValueError(
                        f"metadata item 0x{bytenr:x} has no live tree block")
                if live[bytenr] != (level, owner):
                    raise ValueError(
                        f"metadata item 0x{bytenr:x} is "
                        f"level={level} owner={owner}, tree has "
                        f"level={live[bytenr][0]} owner={live[bytenr][1]}")
            for bytenr, (level, tree) in live.items():
                if tracked_group(bytenr, NODE_SIZE) is None:
                    continue
                if bytenr not in metadata:
                    raise ValueError(
                        f"live tree block 0x{bytenr:x} (tree {tree}, "
                        f"level {level}) has no metadata item")

            # Every data extent record must match one file extent, and every
            # file extent must have a record.
            for (bytenr, length), (ref_root, ref_inode, ref_offset,
                                   ref_count) in data.items():
                if not (chunk_logical <= bytenr and
                        bytenr + length <= chunk_end):
                    raise ValueError(
                        f"data extent 0x{bytenr:x}+0x{length:x} is outside "
                        f"the chunk")
                found = data_refs.get((bytenr, length))
                if not found:
                    raise ValueError(
                        f"data extent 0x{bytenr:x}+0x{length:x} is not "
                        f"referenced by the filesystem tree")
                if ref_root != FS_TREE or (ref_inode, ref_offset) not in found:
                    raise ValueError(
                        f"data extent 0x{bytenr:x} has a stale ref")
                if ref_count != 1:
                    raise ValueError(
                        f"data extent 0x{bytenr:x} has count {ref_count}")
            for (bytenr, length) in data_refs:
                if (bytenr, length) not in data:
                    raise ValueError(
                        f"file extent 0x{bytenr:x}+0x{length:x} has no "
                        f"extent record")

            # Records must not overlap each other, a free range, or the
            # allocator's append cursor.
            ranges = [(bytenr, bytenr + length) for bytenr, length in data]
            ranges.extend((bytenr, bytenr + NODE_SIZE) for bytenr in metadata)
            ranges.sort()
            for first, second in zip(ranges, ranges[1:]):
                if first[1] > second[0]:
                    raise ValueError(
                        f"extents 0x{first[0]:x} and 0x{second[0]:x} overlap")
            for start, end in ranges:
                if end > cursor:
                    raise ValueError(
                        f"extent 0x{start:x}+0x{end - start:x} is beyond the "
                        f"allocator cursor 0x{cursor:x}")
                for free_start, free_end in free_ranges:
                    if start < free_end and end > free_start:
                        raise ValueError(
                            f"extent 0x{start:x} overlaps free range "
                            f"0x{free_start:x}+0x{free_end - free_start:x}")

            used = sum(length for _, length in data) + NODE_SIZE * len(metadata)
            if require_block_group:
                used_by_group = {group[0]: 0 for group in groups}
                for bytenr, length in data:
                    group = tracked_group(bytenr, length)
                    if group is None or group[4] & BLOCK_GROUP_SYSTEM:
                        raise ValueError(
                            f"data extent 0x{bytenr:x} is not in the mixed "
                            f"chunk")
                    used_by_group[group[0]] += length
                for bytenr in metadata:
                    group = tracked_group(bytenr, NODE_SIZE)
                    used_by_group[group[0]] += NODE_SIZE
                for group in groups:
                    if group[2] != used_by_group[group[0]]:
                        raise ValueError(
                            f"block group 0x{group[0]:x} used {group[2]} does "
                            f"not match its extent records "
                            f"({used_by_group[group[0]]})")
    except (ValueError, OSError) as error:
        print(f"[fixture] extent tree check failed: {error}", file=sys.stderr)
        return 1

    print(f"[fixture] extent tree OK: metadata={len(metadata)} "
          f"data={len(data)} used={used} chunk=0x{chunk_logical:x} "
          f"groups={len(groups)}")
    return 0


def find_root_item(image, root: int, level: int, objectid: int):
    for leaf in walk_tree_leaves(image, root, level):
        for key, payload in leaf_items(leaf):
            if key[0] == objectid and key[1] == ROOT_ITEM:
                return payload
    return None


def dir_names(items):
    """Map child name -> (inode, file_type) for DIR_ITEM payloads."""
    names = {}
    for key, payload in items:
        if key[1] != DIR_ITEM or len(payload) < 30:
            continue
        name_len = struct.unpack_from("<H", payload, 27)[0]
        if len(payload) < 30 + name_len:
            continue
        name = payload[30:30 + name_len].decode("utf-8", "replace")
        names[name] = (struct.unpack_from("<Q", payload, 0)[0], payload[29])
    return names


def verify_mutated_tree(path: str, present, absent, root_names) -> int:
    """Walk the on-disk trees and check the S2 entries independently."""
    try:
        with open(path, "rb") as image:
            image.seek(SUPER_OFFSET)
            raw = image.read(4096)
            if len(raw) != 4096 or raw[0x40:0x48] != b"_BHRfS_M":
                raise ValueError("bad superblock")
            if blake2b256(raw[32:]) != raw[0:32]:
                raise ValueError("superblock checksum mismatch")
            root = struct.unpack_from("<Q", raw, 0x50)[0]
            root_level = raw[0xC6]
            generation = struct.unpack_from("<Q", raw, 0x48)[0]

            fs_root_item = find_root_item(image, root, root_level, FS_TREE)
            if fs_root_item is None or len(fs_root_item) < 239:
                raise ValueError("filesystem root item is missing")
            fs_bytenr = struct.unpack_from("<Q", fs_root_item, 176)[0]
            fs_level = fs_root_item[238]

            root_entries = {}
            s2dir_inode = None
            for leaf in walk_tree_leaves(image, fs_bytenr, fs_level):
                items = list(leaf_items(leaf))
                for key, payload in items:
                    if key[0] == ROOT_DIR_INODE and key[1] == DIR_ITEM:
                        parsed = dir_names([(key, payload)])
                        root_entries.update(parsed)
            if "s2dir" in root_entries:
                s2dir_inode = root_entries["s2dir"][0]

            s2_entries = {}
            if s2dir_inode is not None:
                for leaf in walk_tree_leaves(image, fs_bytenr, fs_level):
                    for key, payload in leaf_items(leaf):
                        if key[0] == s2dir_inode and key[1] == DIR_ITEM:
                            s2_entries.update(dir_names([(key, payload)]))

        missing = [name for name in root_names if name not in root_entries]
        if missing:
            raise ValueError(f"original entries missing: {missing}")
        missing = [name for name in present if name not in s2_entries]
        if missing:
            raise ValueError(f"created entries missing: {missing}")
        unexpected = [name for name in absent if name in s2_entries]
        if unexpected:
            raise ValueError(f"removed entries still present: {unexpected}")
    except (ValueError, OSError) as error:
        print(f"[fixture] mutated tree check failed: {error}", file=sys.stderr)
        return 1

    print(f"[fixture] mutated tree OK: generation={generation} "
          f"fs_root=0x{fs_bytenr:x} s2dir={s2dir_inode} "
          f"s2_entries={len(s2_entries)}")
    return 0


def find_dir_entry(image, fs_root: int, fs_level: int, dir_inode: int,
                   name: str):
    """Resolve a name under `dir_inode` to a child inode number.

    `name` may contain `/`-separated components; each intermediate component
    is resolved as a directory entry in the current inode.
    """
    current = dir_inode
    for component in name.split("/"):
        if not component:
            continue
        target = component.encode()
        child = None
        for leaf in walk_tree_leaves(image, fs_root, fs_level):
            for key, payload in leaf_items(leaf):
                if key[0] != current or key[1] != DIR_ITEM or len(payload) < 30:
                    continue
                name_len = struct.unpack_from("<H", payload, 27)[0]
                if len(payload) < 30 + name_len:
                    continue
                if payload[30:30 + name_len] == target:
                    child = struct.unpack_from("<Q", payload, 0)[0]
                    break
            if child is not None:
                break
        if child is None:
            return None
        current = child
    return current


def collect_csum_items(image, csum_root: int, csum_level: int):
    items = []
    for leaf in walk_tree_leaves(image, csum_root, csum_level):
        for key, payload in leaf_items(leaf):
            if key[1] == EXTENT_CSUM and key[2] > 0:
                items.append((key[0], key[0] + key[2], payload))
    return items


def csum_for(csum_items, sector: int) -> bytes:
    for start, end, payload in csum_items:
        if start <= sector < end:
            offset = ((sector - start) // 4096) * 32
            if offset + 32 <= len(payload):
                return payload[offset:offset + 32]
    raise ValueError(f"no checksum covers sector 0x{sector:x}")


def pattern_bytes(mul: int, add: int, length: int) -> bytes:
    return bytes(((i * mul + add) & 0xFF) for i in range(length))


def pattern_segment(mul: int, add: int, start: int, length: int) -> bytes:
    """Pattern bytes for [start, start+length): byte at offset o is o*mul+add."""
    return bytes((((start + i) * mul + add) & 0xFF) for i in range(length))


def expected_data(pattern: str) -> bytes:
    if pattern == "a":
        return pattern_bytes(11, 3, 8192)
    if pattern == "b":
        return pattern_bytes(13, 7, 8192)
    if pattern == "final":
        return pattern_bytes(13, 7, 8192) + pattern_bytes(17, 9, 4096)[:2048]
    if pattern == "large":
        overwrite = 0x40000
        overwrite_len = 5120
        trunc_len = 700 * 1024
        append_len = 100 * 1024
        return (pattern_segment(7, 1, 0, overwrite) +
                pattern_segment(13, 5, overwrite, overwrite_len) +
                pattern_segment(7, 1, overwrite + overwrite_len,
                                trunc_len - overwrite - overwrite_len) +
                pattern_segment(17, 9, trunc_len, append_len))
    if pattern == "mega":
        return pattern_segment(23, 11, 0, 12 * 1024 * 1024)
    if pattern == "staged":
        return pattern_segment(19, 7, 0, 3 * 65536)
    if pattern == "stagedprefix":
        return pattern_segment(19, 7, 0, 2 * 65536)
    if pattern == "s4a":
        return pattern_bytes(11, 3, 8192)
    if pattern == "s4b":
        return pattern_bytes(13, 7, 12288)
    if pattern in ("s4c1", "s4c2", "s4c3"):
        chunks = int(pattern[-1])
        return pattern_segment(19, 7, 0, chunks * 65536)
    raise ValueError(f"unknown data pattern {pattern}")


CONTROL_MAGIC = b"NVTS4CTL"
# The selector lives between the primary superblock (0x10000) and the journal
# (0x20000), outside every chunk and outside the journal, so it is readable
# even when the superblock is deliberately corrupted.
CONTROL_OFFSET = 0x1F000


def write_control(path: str, scenario: int, phase: int) -> int:
    """Write the S4 scenario/phase selector into the reserved pre-journal area."""
    if scenario < 0 or phase < 0:
        print("[fixture] control scenario/phase must be non-negative",
              file=sys.stderr)
        return 1
    with open(path, "r+b") as image:
        image.seek(0, 2)
        size = image.tell()
        if size < CONTROL_OFFSET + SECTOR:
            print("[fixture] image is too small for a control block",
                  file=sys.stderr)
            return 1
        block = CONTROL_MAGIC + struct.pack("<IIII", 1, scenario, phase, 0)
        image.seek(CONTROL_OFFSET)
        image.write(block.ljust(SECTOR, b"\x00"))
    print(f"[fixture] control scenario={scenario} phase={phase}: {path}")
    return 0


def corrupt_block(path: str, offset: int, byte: int = 0) -> int:
    """Flip one byte in an image block to model media corruption."""
    with open(path, "r+b") as image:
        image.seek(offset + byte)
        old = image.read(1)
        if len(old) != 1:
            print(f"[fixture] block 0x{offset:x} is outside the image",
                  file=sys.stderr)
            return 1
        image.seek(offset + byte)
        image.write(bytes([old[0] ^ 0xFF]))
    print(f"[fixture] corrupted block 0x{offset:x} byte {byte}")
    return 0


def corrupt_data(path: str, name: str) -> int:
    """Flip a byte in the first regular extent of one file."""
    try:
        with open(path, "r+b") as image:
            image.seek(SUPER_OFFSET)
            raw = image.read(4096)
            if len(raw) != 4096 or raw[0x40:0x48] != b"_BHRfS_M":
                raise ValueError("bad superblock")
            if blake2b256(raw[32:]) != raw[0:32]:
                raise ValueError("superblock checksum mismatch")
            root = struct.unpack_from("<Q", raw, 0x50)[0]
            root_level = raw[0xC6]
            root_dir = struct.unpack_from("<Q", raw, 0x80)[0]
            fs_root_item = find_root_item(image, root, root_level, FS_TREE)
            if fs_root_item is None or len(fs_root_item) < 239:
                raise ValueError("filesystem root item is missing")
            fs_bytenr = struct.unpack_from("<Q", fs_root_item, 176)[0]
            fs_level = fs_root_item[238]
            inode = find_dir_entry(image, fs_bytenr, fs_level, root_dir, name)
            if inode is None:
                raise ValueError(f"directory entry {name!r} is missing")

            for leaf in walk_tree_leaves(image, fs_bytenr, fs_level):
                for key, payload in leaf_items(leaf):
                    if key[0] != inode or key[1] != EXTENT_DATA:
                        continue
                    if len(payload) < 53:
                        continue
                    if payload[0x14] != FILE_EXTENT_REG:
                        continue
                    disk_bytenr = struct.unpack_from("<Q", payload, 0x15)[0]
                    image.seek(disk_bytenr + 100)
                    old = image.read(1)
                    if len(old) != 1:
                        raise ValueError("data block is outside the image")
                    image.seek(disk_bytenr + 100)
                    image.write(bytes([old[0] ^ 0xFF]))
                    print(f"[fixture] corrupted {name} data block "
                          f"0x{disk_bytenr:x} byte 100")
                    return 0
            raise ValueError(f"{name} has no regular extent to corrupt")
    except (ValueError, OSError) as error:
        print(f"[fixture] data corruption failed: {error}", file=sys.stderr)
        return 1


def verify_data(path: str, name: str, pattern: str,
                expected_bytes: bytes | None = None) -> int:
    """Walk the on-disk trees and verify one file's data and checksums."""
    try:
        with open(path, "rb") as image:
            image.seek(SUPER_OFFSET)
            raw = image.read(4096)
            if len(raw) != 4096 or raw[0x40:0x48] != b"_BHRfS_M":
                raise ValueError("bad superblock")
            if blake2b256(raw[32:]) != raw[0:32]:
                raise ValueError("superblock checksum mismatch")
            root = struct.unpack_from("<Q", raw, 0x50)[0]
            root_level = raw[0xC6]
            root_dir = struct.unpack_from("<Q", raw, 0x80)[0]

            fs_root_item = find_root_item(image, root, root_level, FS_TREE)
            csum_root_item = find_root_item(image, root, root_level, CSUM_TREE)
            if fs_root_item is None or len(fs_root_item) < 239:
                raise ValueError("filesystem root item is missing")
            if csum_root_item is None or len(csum_root_item) < 239:
                raise ValueError("checksum root item is missing")
            fs_bytenr = struct.unpack_from("<Q", fs_root_item, 176)[0]
            fs_level = fs_root_item[238]
            csum_bytenr = struct.unpack_from("<Q", csum_root_item, 176)[0]
            csum_level = csum_root_item[238]

            inode = find_dir_entry(image, fs_bytenr, fs_level, root_dir, name)
            if inode is None:
                raise ValueError(f"directory entry {name!r} is missing")

            size = None
            extents = []
            for leaf in walk_tree_leaves(image, fs_bytenr, fs_level):
                for key, payload in leaf_items(leaf):
                    if key[0] != inode:
                        continue
                    if key[1] == INODE_ITEM and len(payload) >= 0x20:
                        size = struct.unpack_from("<Q", payload, 0x10)[0]
                    elif key[1] == EXTENT_DATA:
                        extents.append((key[2], payload))
            if size is None:
                raise ValueError("inode item is missing")
            extents.sort(key=lambda entry: entry[0])

            csum_items = collect_csum_items(image, csum_bytenr, csum_level)
            content = bytearray(size)
            for file_offset, payload in extents:
                if len(payload) < 53:
                    raise ValueError("truncated extent item")
                extent_type = payload[0x14]
                disk_bytenr, disk_num_bytes, extent_offset, num_bytes = \
                    struct.unpack_from("<QQQQ", payload, 0x15)
                if extent_type == FILE_EXTENT_INLINE:
                    data = payload[53:53 + num_bytes]
                    if len(data) != num_bytes:
                        raise ValueError("truncated inline extent")
                elif extent_type == FILE_EXTENT_REG:
                    if disk_bytenr == 0 or disk_num_bytes == 0:
                        raise ValueError("invalid regular extent")
                    data = bytearray()
                    for sector in range(disk_bytenr,
                                        disk_bytenr + disk_num_bytes, 4096):
                        image.seek(sector)
                        block = image.read(4096)
                        if len(block) != 4096:
                            raise ValueError("missing data block")
                        if blake2b256(block) != csum_for(csum_items, sector):
                            raise ValueError(
                                f"data checksum mismatch at 0x{sector:x}")
                        data.extend(block)
                    data = bytes(data[extent_offset:extent_offset + num_bytes])
                else:
                    raise ValueError(f"unexpected extent type {extent_type}")

                end = file_offset + len(data)
                if end > size:
                    raise ValueError("extent exceeds the inode size")
                content[file_offset:end] = data

            expected = expected_bytes if expected_bytes is not None else expected_data(pattern)
            if len(expected) != size:
                raise ValueError(
                    f"file size is {size}, expected {len(expected)}")
            if bytes(content) != expected:
                for index, (got, want) in enumerate(zip(content, expected)):
                    if got != want:
                        raise ValueError(
                            f"data mismatch at offset {index}: "
                            f"0x{got:02x} != 0x{want:02x}")
                raise ValueError("data mismatch")
    except (ValueError, OSError) as error:
        print(f"[fixture] data check failed: {error}", file=sys.stderr)
        return 1

    description = "exact-content" if expected_bytes is not None else f"pattern={pattern}"
    print(f"[fixture] data OK: {name} {description} size={size} "
          f"extents={len(extents)} csums={len(csum_items)}")
    return 0


def fill_expected(size: int, line_len: int) -> bytes:
    """Reproduce user_prog/fileutil.c's deterministic fill pattern exactly."""
    if line_len < 16 or line_len > 1024 or size == 0 or size % line_len != 0:
        raise ValueError("invalid fill geometry")
    line_count = size // line_len
    out = bytearray(size)
    for line in range(line_count):
        base = line * line_len
        prefix = f"L{line:08d}:".encode("ascii")
        out[base:base + 10] = prefix
        for col in range(10, line_len - 1):
            out[base + col] = ord("a") + ((line * 7 + (col - 10) * 3) % 26)
        out[base + line_len - 1] = 0x0A
    return bytes(out)


def verify_absent(path: str, name: str) -> int:
    """Check that a writable fixture no longer has a directory entry."""
    try:
        with open(path, "rb") as image:
            image.seek(SUPER_OFFSET)
            raw = image.read(4096)
            if len(raw) != 4096 or raw[0x40:0x48] != b"_BHRfS_M":
                raise ValueError("bad superblock")
            if blake2b256(raw[32:]) != raw[0:32]:
                raise ValueError("superblock checksum mismatch")
            root = struct.unpack_from("<Q", raw, 0x50)[0]
            root_level = raw[0xC6]
            root_dir = struct.unpack_from("<Q", raw, 0x80)[0]
            fs_root_item = find_root_item(image, root, root_level, FS_TREE)
            if fs_root_item is None or len(fs_root_item) < 239:
                raise ValueError("filesystem root item is missing")
            fs_bytenr = struct.unpack_from("<Q", fs_root_item, 176)[0]
            fs_level = fs_root_item[238]
            if find_dir_entry(image, fs_bytenr, fs_level, root_dir,
                              name) is not None:
                raise ValueError(f"directory entry {name!r} still exists")
    except (ValueError, OSError) as error:
        print(f"[fixture] absent check failed: {error}", file=sys.stderr)
        return 1
    print(f"[fixture] data absent OK: {name}")
    return 0


def journal_state(path: str) -> str:
    """Return the newest valid journal header state, or 'none'/'corrupt'."""
    best = None
    for offset, sequence, state in valid_journal_headers(path):
        if best is None or sequence > best[0]:
            best = (sequence, state)
    if best is None:
        return "none"
    if best[1] == -1:
        return "corrupt"
    return JOURNAL_STATES[best[1]]


def valid_journal_headers(path: str):
    """Yield (offset, sequence, state) for valid headers; state -1 = corrupt."""
    with open(path, "rb") as image:
        for offset in (JOURNAL_HEADER_A, JOURNAL_HEADER_B):
            image.seek(offset)
            raw = bytearray(image.read(NODE_SIZE))
            if len(raw) != NODE_SIZE or raw[0:8] != JOURNAL_MAGIC:
                continue
            stored = bytes(raw[0x30:0x50])
            raw[0x30:0x50] = b"\x00" * 32
            if blake2b256(bytes(raw)) != stored:
                yield (offset, 0, -1)
                continue
            version, state, _count = struct.unpack_from("<III", raw, 8)
            sequence = struct.unpack_from("<Q", raw, 0x18)[0]
            if version != 1 or state not in JOURNAL_STATES:
                yield (offset, 0, -1)
                continue
            yield (offset, sequence, state)


def torn_journal(path: str) -> int:
    """Corrupt the checksum of the newest header to model a torn commit write."""
    headers = [h for h in valid_journal_headers(path) if h[2] != -1]
    if not headers:
        print("[fixture] no valid journal header to tear", file=sys.stderr)
        return 1
    offset, sequence, _state = max(headers, key=lambda h: h[1])
    with open(path, "r+b") as image:
        image.seek(offset + 0x30)
        byte = image.read(1)
        image.seek(offset + 0x30)
        image.write(bytes([byte[0] ^ 0xFF]))
    print(f"[fixture] tore journal header at 0x{offset:x} (sequence {sequence})")
    return 0


def verify_scratch(path: str, pattern: str) -> int:
    expected = scratch_fill(PATTERN_SEEDS[pattern])
    with open(path, "rb") as image:
        for block in (SCRATCH_BLOCK_1, SCRATCH_BLOCK_2):
            image.seek(block)
            data = image.read(NODE_SIZE)
            if data != expected:
                print(f"[fixture] scratch 0x{block:x} is not pattern {pattern}",
                      file=sys.stderr)
                return 1
    print(f"[fixture] scratch blocks hold pattern {pattern}: {path}")
    return 0


def verify_journal(path: str, expected: str) -> int:
    state = journal_state(path)
    if state != expected:
        print(f"[fixture] journal state is {state}, expected {expected}",
              file=sys.stderr)
        return 1
    print(f"[fixture] journal state {state}: {path}")
    return 0


def verify_image(path: str, expected_variant: str = "good") -> int:
    with open(path, "rb") as image:
        image.seek(SUPER_OFFSET)
        raw = image.read(4096)
        if len(raw) != 4096:
            print("[fixture] truncated superblock", file=sys.stderr)
            return 1
        if raw[0x40:0x48] != b"_BHRfS_M":
            print("[fixture] bad magic", file=sys.stderr)
            return 1

        csum = blake2b256(raw[32:])
        csum_ok = csum == raw[0:32]
        if expected_variant == "bad-super":
            if csum_ok:
                print("[fixture] expected a superblock checksum mismatch", file=sys.stderr)
                return 1
        elif not csum_ok:
            print("[fixture] superblock checksum is invalid", file=sys.stderr)
            return 1

        incompat = struct.unpack_from("<Q", raw, 0xBC)[0]
        if expected_variant == "unsupported":
            if not (incompat & INCOMPAT_COMPRESS_ZSTD):
                print("[fixture] expected unsupported feature bits", file=sys.stderr)
                return 1
        elif incompat & ~SUPPORTED_INCOMPAT:
            print(f"[fixture] unexpected incompat flags 0x{incompat:x}", file=sys.stderr)
            return 1

        for block, owner in ((CHUNK_TREE_BLOCK, CHUNK_TREE),
                             (ROOT_TREE_BLOCK, ROOT_TREE),
                             (FS_TREE_BLOCK, FS_TREE),
                             (CSUM_TREE_BLOCK, CSUM_TREE)):
            image.seek(block)
            node = image.read(NODE_SIZE)
            if len(node) != NODE_SIZE:
                print(f"[fixture] missing node at 0x{block:x}", file=sys.stderr)
                return 1
            if struct.unpack_from("<Q", node, 0x30)[0] != block:
                print(f"[fixture] node bytenr mismatch at 0x{block:x}", file=sys.stderr)
                return 1
            if struct.unpack_from("<Q", node, 0x58)[0] != owner:
                print(f"[fixture] node owner mismatch at 0x{block:x}", file=sys.stderr)
                return 1
            node_ok = blake2b256(node[32:]) == node[0:32]
            if expected_variant == "bad-node" and block == FS_TREE_BLOCK:
                if node_ok:
                    print("[fixture] expected a node checksum mismatch", file=sys.stderr)
                    return 1
            elif not node_ok:
                print(f"[fixture] node checksum is invalid at 0x{block:x}", file=sys.stderr)
                return 1

        image.seek(BIG_DATA_START)
        big = image.read(BIG_DATA_LEN)
        digests = b"".join(blake2b256(big[i:i + 4096])
                           for i in range(0, BIG_DATA_LEN, 4096))
        image.seek(CSUM_TREE_BLOCK)
        csum_node = image.read(NODE_SIZE)
        # Item data for the first key is at the end of the leaf.
        item_offset = struct.unpack_from("<I", csum_node, HEADER_SIZE + 17)[0]
        item_size = struct.unpack_from("<I", csum_node, HEADER_SIZE + 21)[0]
        payload = csum_node[HEADER_SIZE + item_offset:HEADER_SIZE + item_offset + item_size]
        data_ok = payload[:len(digests)] == digests
        if expected_variant == "bad-data":
            if data_ok:
                print("[fixture] expected a data checksum mismatch", file=sys.stderr)
                return 1
        elif not data_ok:
            print("[fixture] data checksum is invalid", file=sys.stderr)
            return 1

    if expected_variant == "journal":
        if verify_scratch(path, "a") != 0:
            return 1
        state = journal_state(path)
        if state != "none":
            print(f"[fixture] expected an empty journal, found {state}",
                  file=sys.stderr)
            return 1
    elif expected_variant == "mutable":
        if verify_alloc_state(path) != 0:
            return 1

    print(f"[fixture] {expected_variant} image OK: {path}")
    return 0


def parse_sys_chunks(superblock: bytes):
    """Return (logical_start, logical_end, physical_start) mappings."""
    size = struct.unpack_from("<I", superblock, 0xA0)[0]
    array_start = 0x32B
    if size == 0 or size > 2048 or array_start + size > len(superblock):
        raise ValueError("invalid sys_chunk_array size")
    mappings = []
    pos = array_start
    end = array_start + size
    while pos < end:
        if pos + 17 + 48 > end:
            raise ValueError("truncated sys_chunk_array record")
        objectid, item_type, chunk_start = struct.unpack_from(
            "<QBQ", superblock, pos)
        if objectid != FIRST_CHUNK or item_type != CHUNK_ITEM:
            raise ValueError("unexpected sys_chunk_array key")
        length, _owner, _stripe_len, _flags = struct.unpack_from(
            "<QQQQ", superblock, pos + 17)
        num_stripes = struct.unpack_from("<H", superblock, pos + 17 + 44)[0]
        if num_stripes != 1 or length == 0 or (length & 0xFFF) != 0:
            raise ValueError("unsupported sys_chunk_array chunk")
        if pos + 17 + 48 + 32 > end:
            raise ValueError("truncated sys_chunk_array stripe")
        devid, physical = struct.unpack_from("<QQ", superblock, pos + 17 + 48)
        if devid != 1:
            raise ValueError("unexpected device id in sys_chunk_array")
        mappings.append((chunk_start, chunk_start + length, physical))
        pos += 17 + 48 + 32 * num_stripes
    if pos != end or not mappings:
        raise ValueError("sys_chunk_array was not consumed exactly")
    return mappings


def map_logical(mappings, logical: int, length: int) -> int:
    for start, end, physical in mappings:
        if start <= logical and logical + length <= end:
            return physical + (logical - start)
    raise ValueError(f"logical range 0x{logical:x}+0x{length:x} is unmapped")


def repair_tree_scan(image: bytes):
    """Walk all reachable trees and return checksum-repair candidates."""
    if len(image) < SUPER_OFFSET + 4096:
        raise ValueError("truncated superblock")
    superblock = image[SUPER_OFFSET:SUPER_OFFSET + 4096]
    if superblock[0x40:0x48] != b"_BHRfS_M":
        raise ValueError("bad superblock magic")
    if blake2b256(superblock[32:]) != superblock[0:32]:
        raise ValueError("superblock checksum mismatch (no backup copy to use)")
    fsid = superblock[0x20:0x30]
    mappings = parse_sys_chunks(superblock)
    root = struct.unpack_from("<Q", superblock, 0x50)[0]
    root_level = superblock[0xC6]
    chunk_root = struct.unpack_from("<Q", superblock, 0x58)[0]
    chunk_level = superblock[0xC7]
    if root_level > 8 or chunk_level > 8:
        raise ValueError("unsupported tree level in superblock")

    queue = [(chunk_root, chunk_level, CHUNK_TREE),
             (root, root_level, ROOT_TREE)]
    visited = {}
    repairs = []
    root_objectids = set()
    while queue:
        logical, level, owner = queue.pop(0)
        if logical == 0 or (logical & 0xFFF) != 0:
            raise ValueError(f"tree block pointer 0x{logical:x} is invalid")
        if logical in visited:
            raise ValueError(f"tree block 0x{logical:x} is shared or cyclic")
        physical = map_logical(mappings, logical, NODE_SIZE)
        if physical < 0 or physical + NODE_SIZE > len(image):
            raise ValueError(f"tree block 0x{logical:x} is outside the image")
        block = bytearray(image[physical:physical + NODE_SIZE])
        if block[0x20:0x30] != fsid:
            raise ValueError(f"tree block 0x{logical:x} has a foreign fsid")
        if struct.unpack_from("<Q", block, 0x30)[0] != logical:
            raise ValueError(f"tree block 0x{logical:x} has a bad bytenr")
        if struct.unpack_from("<Q", block, 0x58)[0] != owner:
            raise ValueError(f"tree block 0x{logical:x} has a bad owner")
        if block[0x64] != level:
            raise ValueError(f"tree block 0x{logical:x} has a bad level")
        nritems = struct.unpack_from("<I", block, 0x60)[0]
        entries = []
        if level == 0:
            if nritems > (NODE_SIZE - HEADER_SIZE) // ITEM_SIZE:
                raise ValueError(f"leaf 0x{logical:x} has too many items")
            array_end = HEADER_SIZE + nritems * ITEM_SIZE
            previous_key = None
            previous_start = NODE_SIZE
            for index in range(nritems):
                at = HEADER_SIZE + index * ITEM_SIZE
                key = struct.unpack_from("<QBQ", block, at)
                offset = struct.unpack_from("<I", block, at + 17)[0]
                size = struct.unpack_from("<I", block, at + 21)[0]
                start = HEADER_SIZE + offset
                end = start + size
                if start < array_end or end > NODE_SIZE or end > previous_start:
                    raise ValueError(f"leaf 0x{logical:x} has a bad item layout")
                if previous_key is not None and key <= previous_key:
                    raise ValueError(f"leaf 0x{logical:x} keys are not sorted")
                entries.append((key, bytes(block[start:end])))
                previous_key = key
                previous_start = start
        else:
            if nritems == 0 or \
                    nritems > (NODE_SIZE - HEADER_SIZE) // KEY_PTR_SIZE:
                raise ValueError(f"internal node 0x{logical:x} has a bad count")
            previous_key = None
            for index in range(nritems):
                at = HEADER_SIZE + index * KEY_PTR_SIZE
                key = struct.unpack_from("<QBQ", block, at)
                child = struct.unpack_from("<Q", block, at + 17)[0]
                if child == 0 or (child & 0xFFF) != 0:
                    raise ValueError(
                        f"internal node 0x{logical:x} has a bad child")
                if previous_key is not None and key <= previous_key:
                    raise ValueError(
                        f"internal node 0x{logical:x} keys are not sorted")
                entries.append((key, child,
                                struct.unpack_from("<Q", block, at + 25)[0]))
                previous_key = key

        checksum_ok = blake2b256(bytes(block[32:])) == bytes(block[0:32])
        if not checksum_ok:
            repairs.append((logical, owner, level, bytes(block)))

        if level > 0:
            for _key, child, _gen in entries:
                queue.append((child, level - 1, owner))
        elif owner == ROOT_TREE:
            for key, payload in entries:
                if key[1] != ROOT_ITEM:
                    continue
                if len(payload) < 239:
                    raise ValueError("truncated root item")
                root_objectids.add(key[0])
                child_root = struct.unpack_from("<Q", payload, 176)[0]
                child_level = payload[238]
                if child_level > 8:
                    raise ValueError("unsupported child root level")
                if child_root:
                    queue.append((child_root, child_level, key[0]))
        visited[logical] = (owner, level, checksum_ok)
    return mappings, visited, repairs, root_objectids


def verify_all_data_checksums(path: str) -> int:
    """Verify every regular/prealloc file extent against EXTENT_CSUM."""
    try:
        with open(path, "rb") as image:
            raw = image.read()
        if len(raw) < SUPER_OFFSET + 4096:
            raise ValueError("truncated superblock")
        superblock = raw[SUPER_OFFSET:SUPER_OFFSET + 4096]
        if superblock[0x40:0x48] != b"_BHRfS_M" or \
                blake2b256(superblock[32:]) != superblock[0:32]:
            raise ValueError("invalid superblock")
        mappings = parse_sys_chunks(superblock)
        root = struct.unpack_from("<Q", superblock, 0x50)[0]
        root_level = superblock[0xC6]
        fs_item = find_root_item_from_bytes(raw, mappings, root, root_level,
                                            FS_TREE)
        csum_item = find_root_item_from_bytes(raw, mappings, root, root_level,
                                              CSUM_TREE)
        if fs_item is None or csum_item is None or \
                len(fs_item) < 239 or len(csum_item) < 239:
            raise ValueError("filesystem or checksum root item is missing")
        fs_root = struct.unpack_from("<Q", fs_item, 176)[0]
        fs_level = fs_item[238]
        csum_root = struct.unpack_from("<Q", csum_item, 176)[0]
        csum_level = csum_item[238]

        def read_leaf(block: bytes):
            for index in range(struct.unpack_from("<I", block, 0x60)[0]):
                at = HEADER_SIZE + index * ITEM_SIZE
                key = struct.unpack_from("<QBQ", block, at)
                offset = struct.unpack_from("<I", block, at + 17)[0]
                size = struct.unpack_from("<I", block, at + 21)[0]
                yield key, block[HEADER_SIZE + offset:HEADER_SIZE + offset + size]

        def leaves(tree_root: int, level: int):
            work = [(tree_root, level)]
            while work:
                logical, node_level = work.pop(0)
                physical = map_logical(mappings, logical, NODE_SIZE)
                block = raw[physical:physical + NODE_SIZE]
                if len(block) != NODE_SIZE:
                    raise ValueError("truncated tree block")
                if blake2b256(block[32:]) != block[0:32]:
                    raise ValueError(
                        f"tree block 0x{logical:x} checksum mismatch")
                nritems = struct.unpack_from("<I", block, 0x60)[0]
                if node_level > 0:
                    children = []
                    for index in range(nritems):
                        at = HEADER_SIZE + index * KEY_PTR_SIZE
                        children.append(
                            (struct.unpack_from("<Q", block, at + 17)[0],
                             node_level - 1))
                    work = children + work
                else:
                    yield block

        csum_items = []
        for block in leaves(csum_root, csum_level):
            for key, payload in read_leaf(block):
                if key[1] == EXTENT_CSUM and key[2] > 0:
                    csum_items.append((key[0], key[0] + key[2], payload))

        checked = 0
        for block in leaves(fs_root, fs_level):
            for key, payload in read_leaf(block):
                if key[1] != EXTENT_DATA or len(payload) < 53:
                    continue
                extent_type = payload[0x14]
                if extent_type not in (FILE_EXTENT_REG, FILE_EXTENT_PREALLOC):
                    continue
                disk_bytenr = struct.unpack_from("<Q", payload, 0x15)[0]
                disk_num_bytes = struct.unpack_from("<Q", payload, 0x1D)[0]
                if disk_bytenr == 0 or disk_num_bytes == 0:
                    continue
                physical = map_logical(mappings, disk_bytenr, disk_num_bytes)
                data = raw[physical:physical + disk_num_bytes]
                if len(data) != disk_num_bytes:
                    raise ValueError("truncated data extent")
                for offset in range(0, disk_num_bytes, NODE_SIZE):
                    digest = blake2b256(data[offset:offset + NODE_SIZE])
                    expected = csum_for(csum_items, disk_bytenr + offset)
                    if digest != expected:
                        raise ValueError(
                            f"data checksum mismatch at 0x{disk_bytenr + offset:x}")
                    checked += 1
    except (ValueError, OSError) as error:
        print(f"[fixture] data checksum check failed: {error}",
              file=sys.stderr)
        return 1
    print(f"[fixture] data checksums OK: blocks={checked}")
    return 0


def find_root_item_from_bytes(raw: bytes, mappings, root: int, level: int,
                              objectid: int):
    def leaves(tree_root: int, node_level: int):
        work = [(tree_root, node_level)]
        while work:
            logical, lvl = work.pop(0)
            physical = map_logical(mappings, logical, NODE_SIZE)
            block = raw[physical:physical + NODE_SIZE]
            if len(block) != NODE_SIZE or blake2b256(block[32:]) != block[0:32]:
                raise ValueError(f"tree block 0x{logical:x} is invalid")
            nritems = struct.unpack_from("<I", block, 0x60)[0]
            if lvl > 0:
                children = []
                for index in range(nritems):
                    at = HEADER_SIZE + index * KEY_PTR_SIZE
                    children.append(
                        (struct.unpack_from("<Q", block, at + 17)[0], lvl - 1))
                work = children + work
            else:
                yield block

    for block in leaves(root, level):
        for index in range(struct.unpack_from("<I", block, 0x60)[0]):
            at = HEADER_SIZE + index * ITEM_SIZE
            key = struct.unpack_from("<QBQ", block, at)
            if key[0] != objectid or key[1] != ROOT_ITEM:
                continue
            offset = struct.unpack_from("<I", block, at + 17)[0]
            size = struct.unpack_from("<I", block, at + 21)[0]
            return block[HEADER_SIZE + offset:HEADER_SIZE + offset + size]
    return None


def verify_image_full(path: str, root_objectids) -> bool:
    """Run the full data/tree/allocator verifier set on one image path."""
    with open(path, "rb") as handle:
        handle.seek(ALLOC_STATE_OFFSET)
        has_alloc = handle.read(8) == ALLOC_MAGIC
    ok = verify_all_data_checksums(path) == 0
    if ok and has_alloc:
        ok = verify_alloc_state(path) == 0
        if EXTENT_TREE in root_objectids:
            ok = ok and verify_extent_tree(path) == 0
        else:
            ok = ok and verify_image(path, "mutable") == 0
    elif ok:
        ok = verify_image(path, "good") == 0
    return ok


def repair_image(path: str) -> int:
    """Conservatively repair one structurally valid metadata checksum.

    The image is only replaced after the repaired copy passes the normal
    data-checksum, extent-tree, allocator, and static-layout verifiers. A bad
    superblock, bad data, bad journal/tree semantics, or more than one damaged
    metadata block is reported as unrecoverable and the image is not modified.
    """
    try:
        with open(path, "rb") as handle:
            original = handle.read()
        _mappings, _visited, repairs, root_objectids = repair_tree_scan(original)
    except (ValueError, OSError) as error:
        print(f"[fixture] repair refused: {error}", file=sys.stderr)
        return 1

    if not repairs:
        if not verify_image_full(path, root_objectids):
            print("[fixture] repair refused: image verification failed and "
                  "no repairable metadata checksum was found", file=sys.stderr)
            return 1
        print(f"[fixture] repair: no metadata checksum damage in {path}")
        return 0
    if len(repairs) > 1:
        print(f"[fixture] repair refused: {len(repairs)} metadata blocks "
              f"have checksum mismatches", file=sys.stderr)
        return 1

    logical, owner, level, block = repairs[0]
    repaired = bytearray(original)
    physical = map_logical(_mappings, logical, NODE_SIZE)
    fixed = bytearray(block)
    fixed[0:32] = blake2b256(bytes(fixed[32:]))
    repaired[physical:physical + NODE_SIZE] = fixed

    import os
    import tempfile
    directory = os.path.dirname(os.path.abspath(path)) or "."
    fd, temporary = tempfile.mkstemp(prefix=".novat-repair-", dir=directory)
    try:
        with os.fdopen(fd, "wb") as handle:
            handle.write(repaired)
            handle.flush()
            os.fsync(handle.fileno())

        ok = verify_image_full(temporary, root_objectids)
        if not ok:
            print("[fixture] repair refused: the repaired copy did not pass "
                  "the full verifier", file=sys.stderr)
            return 1
        os.replace(temporary, path)
        temporary = ""
    finally:
        if temporary and os.path.exists(temporary):
            try:
                os.unlink(temporary)
            except OSError:
                pass

    print(f"[fixture] repair: recomputed checksum for tree block "
          f"0x{logical:x} (owner {owner}, level {level}); image verified")
    return 0


VARIANTS = ("good", "bad-super", "unsupported", "bad-node", "bad-data",
            "journal", "mutable")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", help="image path to create")
    parser.add_argument("--size-mb", type=int, default=32)
    parser.add_argument("--label", default="NOVATBTRFSGOOD")
    parser.add_argument("--variant", choices=VARIANTS, default="good")
    parser.add_argument("--alloc-version", type=int, default=ALLOC_VERSION,
                        help="on-disk NVTALLOC state version (mutable variant)")
    parser.add_argument("--verify", metavar="IMAGE",
                        help="verify an existing image instead of creating one")
    parser.add_argument("--verify-variant", choices=VARIANTS, default="good")
    parser.add_argument("--verify-scratch", metavar="IMAGE",
                        help="check the S1 journal scratch blocks")
    parser.add_argument("--expect-pattern", choices=("a", "b", "c"), default="a",
                        help="expected scratch pattern for --verify-scratch")
    parser.add_argument("--verify-journal", metavar="IMAGE",
                        help="check the S1 journal header state")
    parser.add_argument("--expect-journal",
                        choices=("none", "committed", "applied"), default="none",
                        help="expected state for --verify-journal")
    parser.add_argument("--torn-journal", metavar="IMAGE",
                        help="corrupt the newest journal header checksum")
    parser.add_argument("--verify-alloc", metavar="IMAGE",
                        help="check the S2 allocator state block")
    parser.add_argument("--exhaust-allocator", metavar="IMAGE",
                        help="move a mutable fixture allocator cursor to chunk end")
    parser.add_argument("--min-generation", type=int, default=0,
                        help="minimum superblock generation for --verify-alloc")
    parser.add_argument("--require-commit", action="store_true",
                        help="require --verify-alloc to prove a tree commit")
    parser.add_argument("--verify-tree", metavar="IMAGE",
                        help="walk the on-disk trees and check the S2 entries")
    parser.add_argument("--present", action="append", default=[],
                        help="name expected under /s2dir for --verify-tree")
    parser.add_argument("--absent", action="append", default=[],
                        help="name that must be gone from /s2dir for --verify-tree")
    parser.add_argument("--verify-data", metavar="IMAGE",
                        help="walk the on-disk trees and verify one file's data")
    parser.add_argument("--verify-extents", metavar="IMAGE",
                        help="walk and cross-check the extent tree")
    parser.add_argument("--verify-csums", metavar="IMAGE",
                        help="verify every file data extent against EXTENT_CSUM")
    parser.add_argument("--repair", metavar="IMAGE",
                        help="conservatively repair one metadata checksum "
                             "mismatch after structural verification")
    parser.add_argument("--absent-data", metavar="IMAGE",
                        help="check that --data-name has no directory entry")
    parser.add_argument("--data-name", default="s3data.bin",
                        help="file name for --verify-data/--absent-data")
    parser.add_argument("--data-pattern",
                        choices=("a", "b", "final", "large", "mega", "staged",
                                 "stagedprefix", "s4a", "s4b",
                                 "s4c1", "s4c2", "s4c3"),
                        default="final",
                        help="expected content for --verify-data")
    parser.add_argument("--verify-text", metavar="IMAGE",
                        help="verify exact UTF-8 text content and checksums")
    parser.add_argument("--text-name", default="s5-note.txt",
                        help="file name for --verify-text")
    parser.add_argument("--expected-text", default="s5-persistence-marker",
                        help="exact UTF-8 text for --verify-text")
    parser.add_argument("--verify-fill", metavar="IMAGE",
                        help="verify one file against fileutil fill's exact bytes")
    parser.add_argument("--fill-name", default="u2-big.txt",
                        help="file name for --verify-fill")
    parser.add_argument("--fill-bytes", type=int, default=2 * 1024 * 1024,
                        help="expected byte size for --verify-fill")
    parser.add_argument("--fill-line-len", type=int, default=1024,
                        help="line length used with fileutil fill")
    parser.add_argument("--control", metavar="IMAGE",
                        help="write the S4 scenario/phase control block")
    parser.add_argument("--scenario", type=int, default=1,
                        help="S4 scenario id for --control")
    parser.add_argument("--phase", type=int, default=1,
                        help="S4 boot phase for --control")
    parser.add_argument("--corrupt-block", metavar="IMAGE",
                        help="flip one byte in a block to model media corruption")
    parser.add_argument("--block-offset", type=lambda value: int(value, 0),
                        default=CSUM_TREE_BLOCK,
                        help="block offset for --corrupt-block")
    parser.add_argument("--block-byte", type=lambda value: int(value, 0),
                        default=2000,
                        help="byte offset inside the block for --corrupt-block")
    parser.add_argument("--corrupt-data", metavar="IMAGE",
                        help="flip a byte in one file's first data extent")
    args = parser.parse_args()

    if args.verify:
        return verify_image(args.verify, args.verify_variant)
    if args.verify_scratch:
        return verify_scratch(args.verify_scratch, args.expect_pattern)
    if args.verify_journal:
        return verify_journal(args.verify_journal, args.expect_journal)
    if args.verify_alloc:
        return verify_alloc_state(args.verify_alloc, args.min_generation,
                                  args.require_commit)
    if args.exhaust_allocator:
        return exhaust_allocator(args.exhaust_allocator)
    if args.verify_tree:
        return verify_mutated_tree(args.verify_tree, args.present, args.absent,
                                   ("hello.txt", "docs", "big.bin",
                                    "sparse.bin"))
    if args.verify_data:
        return verify_data(args.verify_data, args.data_name, args.data_pattern)
    if args.verify_extents:
        return verify_extent_tree(args.verify_extents)
    if args.verify_csums:
        return verify_all_data_checksums(args.verify_csums)
    if args.repair:
        return repair_image(args.repair)
    if args.absent_data:
        return verify_absent(args.absent_data, args.data_name)
    if args.verify_text:
        return verify_data(args.verify_text, args.text_name, "",
                           args.expected_text.encode("utf-8"))
    if args.verify_fill:
        try:
            expected_fill = fill_expected(args.fill_bytes, args.fill_line_len)
        except ValueError as error:
            print(f"[fixture] invalid fill request: {error}", file=sys.stderr)
            return 2
        return verify_data(args.verify_fill, args.fill_name, "", expected_fill)
    if args.torn_journal:
        return torn_journal(args.torn_journal)
    if args.control:
        return write_control(args.control, args.scenario, args.phase)
    if args.corrupt_block:
        return corrupt_block(args.corrupt_block, args.block_offset,
                             args.block_byte)
    if args.corrupt_data:
        return corrupt_data(args.corrupt_data, args.data_name)
    if not args.output:
        parser.error("--output is required when not verifying")
    build_image(args.output, args.size_mb, args.label, args.variant,
                args.alloc_version)
    print(f"[fixture] wrote {args.variant} image: {args.output}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
