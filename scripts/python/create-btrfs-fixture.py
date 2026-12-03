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
CHUNK_ITEM = 228

FILE_EXTENT_INLINE = 0
FILE_EXTENT_REG = 1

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


def build_image(path: str, size_mb: int, label: str, variant: str) -> None:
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

    with open(path, "wb") as image:
        image.truncate(total_bytes)
        image.seek(SUPER_OFFSET)
        image.write(superblock)
        for offset, data in blocks.items():
            image.seek(offset)
            image.write(data)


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

    print(f"[fixture] {expected_variant} image OK: {path}")
    return 0


VARIANTS = ("good", "bad-super", "unsupported", "bad-node", "bad-data",
            "journal")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", help="image path to create")
    parser.add_argument("--size-mb", type=int, default=32)
    parser.add_argument("--label", default="NOVATBTRFSGOOD")
    parser.add_argument("--variant", choices=VARIANTS, default="good")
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
    args = parser.parse_args()

    if args.verify:
        return verify_image(args.verify, args.verify_variant)
    if args.verify_scratch:
        return verify_scratch(args.verify_scratch, args.expect_pattern)
    if args.verify_journal:
        return verify_journal(args.verify_journal, args.expect_journal)
    if args.torn_journal:
        return torn_journal(args.torn_journal)
    if not args.output:
        parser.error("--output is required when not verifying")
    build_image(args.output, args.size_mb, args.label, args.variant)
    print(f"[fixture] wrote {args.variant} image: {args.output}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
