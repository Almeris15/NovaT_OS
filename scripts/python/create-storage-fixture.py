#!/usr/bin/env python3
"""Create and verify the deterministic K2a storage fixture image.

The kernel self-test (kernel/drivers/storagetest.c) uses the same layout:
  - sectors 0..1023: read-only fixture pattern
  - sectors 1024..1039: scratch region (kernel writes a different pattern)
  - all other sectors: fixture pattern
"""

import argparse
import struct
import sys

SECTOR_SIZE = 512
MAGIC = b"NOVATST0"
WRITE_MAGIC = b"NOVATWR0"
SCRATCH_LBA = 1024
SCRATCH_LEN = 16
CACHE_LBA = 1032


def fixture_sector(lba: int) -> bytes:
    sector = bytearray(SECTOR_SIZE)
    sector[0:8] = MAGIC
    struct.pack_into("<I", sector, 8, lba & 0xFFFFFFFF)
    struct.pack_into("<I", sector, 12, (~lba) & 0xFFFFFFFF)
    for i in range(16, SECTOR_SIZE):
        sector[i] = (lba * 7 + i * 13) & 0xFF
    return bytes(sector)


def scratch_sector(lba: int) -> bytes:
    sector = bytearray(SECTOR_SIZE)
    sector[0:8] = WRITE_MAGIC
    struct.pack_into("<I", sector, 8, lba & 0xFFFFFFFF)
    struct.pack_into("<I", sector, 12, (~lba) & 0xFFFFFFFF)
    for i in range(16, SECTOR_SIZE):
        sector[i] = (0xA5 ^ (lba * 31) ^ i) & 0xFF
    return bytes(sector)


def create(path: str, size_mb: int) -> None:
    total_sectors = size_mb * 1024 * 1024 // SECTOR_SIZE
    if total_sectors <= SCRATCH_LBA + SCRATCH_LEN:
        raise SystemExit("fixture is too small for the scratch region")
    with open(path, "wb") as image:
        for lba in range(total_sectors):
            image.write(fixture_sector(lba))


def verify(path: str) -> int:
    with open(path, "rb") as image:
        data = image.read()

    if len(data) % SECTOR_SIZE != 0 or len(data) == 0:
        print(f"[fixture] invalid size: {len(data)} bytes", file=sys.stderr)
        return 1

    total_sectors = len(data) // SECTOR_SIZE
    if total_sectors <= SCRATCH_LBA + SCRATCH_LEN:
        print("[fixture] image is too small for the scratch region", file=sys.stderr)
        return 1

    for lba in range(total_sectors):
        actual = data[lba * SECTOR_SIZE:(lba + 1) * SECTOR_SIZE]
        if SCRATCH_LBA <= lba < SCRATCH_LBA + SCRATCH_LEN:
            expected = scratch_sector(lba)
        else:
            expected = fixture_sector(lba)
        if actual != expected:
            print(f"[fixture] mismatch at LBA {lba}", file=sys.stderr)
            return 1

    print(f"[fixture] verified {total_sectors} sectors")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--output")
    parser.add_argument("--verify")
    parser.add_argument("--size-mb", type=int, default=4)
    args = parser.parse_args()

    if args.output:
        create(args.output, args.size_mb)
        print(f"[fixture] wrote {args.output} ({args.size_mb} MiB)")
        return 0
    if args.verify:
        return verify(args.verify)
    parser.error("one of --output or --verify is required")
    return 2


if __name__ == "__main__":
    raise SystemExit(main())
