#!/usr/bin/env python3
import math
import struct
import sys
from pathlib import Path


SECTOR_SIZE = 512
TOTAL_SECTORS = 131072
SECTORS_PER_CLUSTER = 4
RESERVED_SECTORS = 1
FAT_COUNT = 2
ROOT_ENTRY_COUNT = 512
ROOT_SECTORS = ROOT_ENTRY_COUNT * 32 // SECTOR_SIZE
EOC = 0xFFFF


def directory_entry(name, attributes, cluster, size=0):
    entry = bytearray(32)
    entry[:11] = name
    entry[11] = attributes
    struct.pack_into("<H", entry, 20, cluster >> 16)
    struct.pack_into("<H", entry, 26, cluster & 0xFFFF)
    struct.pack_into("<I", entry, 28, size)
    return entry


def main():
    if len(sys.argv) != 5:
        raise SystemExit(
            "usage: create-uefi-image.py BOOTX64.EFI kernel.bin kernel.sig|- output.img\n"
            "       pass '-' for kernel.sig to build an unsigned image (negative test)")
    efi_path, kernel_path, signature_path, output_path = map(Path, sys.argv[1:])
    files = [
        (b"BOOTX64 EFI", efi_path.read_bytes()),
        (b"KERNEL  BIN", kernel_path.read_bytes()),
    ]
    if str(signature_path) != "-":
        files.append((b"KERNEL  SIG", signature_path.read_bytes()))

    fat_sectors = 1
    while True:
        data_sectors = (
            TOTAL_SECTORS - RESERVED_SECTORS - FAT_COUNT * fat_sectors - ROOT_SECTORS
        )
        cluster_count = data_sectors // SECTORS_PER_CLUSTER
        needed = math.ceil((cluster_count + 2) * 2 / SECTOR_SIZE)
        if needed == fat_sectors:
            break
        fat_sectors = needed
    if not 4085 <= cluster_count < 65525:
        raise SystemExit("UEFI image geometry is not FAT16")

    first_data_sector = RESERVED_SECTORS + FAT_COUNT * fat_sectors + ROOT_SECTORS
    image = bytearray(TOTAL_SECTORS * SECTOR_SIZE)
    boot = memoryview(image)[:SECTOR_SIZE]
    boot[0:3] = b"\xeb\x3c\x90"
    boot[3:11] = b"NOVATOS "
    struct.pack_into("<HBHBHHBHHHII", boot, 11,
                     SECTOR_SIZE, SECTORS_PER_CLUSTER, RESERVED_SECTORS, FAT_COUNT,
                     ROOT_ENTRY_COUNT, 0, 0xF8, fat_sectors, 63, 255, 0, TOTAL_SECTORS)
    boot[36] = 0x80
    boot[38] = 0x29
    struct.pack_into("<I", boot, 39, 0x4E4F5641)
    boot[43:54] = b"NOVAT UEFI "
    boot[54:62] = b"FAT16   "
    boot[510:512] = b"\x55\xaa"

    fat = [0] * (cluster_count + 2)
    fat[0], fat[1] = 0xFFF8, EOC
    next_cluster = 2

    def allocate(data):
        nonlocal next_cluster
        count = max(1, math.ceil(len(data) / (SECTOR_SIZE * SECTORS_PER_CLUSTER)))
        first = next_cluster
        chain = list(range(first, first + count))
        next_cluster += count
        for index, cluster in enumerate(chain):
            fat[cluster] = chain[index + 1] if index + 1 < len(chain) else EOC
            start = (first_data_sector + (cluster - 2) * SECTORS_PER_CLUSTER) * SECTOR_SIZE
            part = data[index * SECTOR_SIZE * SECTORS_PER_CLUSTER:
                        (index + 1) * SECTOR_SIZE * SECTORS_PER_CLUSTER]
            image[start:start + len(part)] = part
        return first

    efi_directory = allocate(bytes(SECTOR_SIZE * SECTORS_PER_CLUSTER))
    boot_directory = allocate(bytes(SECTOR_SIZE * SECTORS_PER_CLUSTER))
    file_records = []
    for name, data in files:
        file_records.append((name, allocate(data), len(data)))

    def write_directory(cluster, entries):
        start = (first_data_sector + (cluster - 2) * SECTORS_PER_CLUSTER) * SECTOR_SIZE
        content = b"".join(entries) + b"\0"
        image[start:start + len(content)] = content

    write_directory(efi_directory, [
        directory_entry(b".          ", 0x10, efi_directory),
        directory_entry(b"..         ", 0x10, 0),
        directory_entry(b"BOOT       ", 0x10, boot_directory),
    ])
    write_directory(boot_directory, [
        directory_entry(b".          ", 0x10, boot_directory),
        directory_entry(b"..         ", 0x10, efi_directory),
        directory_entry(file_records[0][0], 0x20, file_records[0][1], file_records[0][2]),
    ])

    root_start = (RESERVED_SECTORS + FAT_COUNT * fat_sectors) * SECTOR_SIZE
    image[root_start:root_start + 32] = directory_entry(b"NOVAT UEFI ", 0x08, 0)
    image[root_start + 32:root_start + 64] = directory_entry(
        b"EFI        ", 0x10, efi_directory)
    # Root entries after the EFI directory: the kernel image and its detached
    # signature blob, both at documented fixed paths (docs/reference/SECURE_BOOT.md).
    offset = 64
    for name, cluster, size in file_records[1:]:
        image[root_start + offset:root_start + offset + 32] = directory_entry(
            name, 0x20, cluster, size)
        offset += 32

    fat_bytes = b"".join(struct.pack("<H", entry) for entry in fat)
    fat_bytes = fat_bytes.ljust(fat_sectors * SECTOR_SIZE, b"\0")
    for index in range(FAT_COUNT):
        start = (RESERVED_SECTORS + index * fat_sectors) * SECTOR_SIZE
        image[start:start + len(fat_bytes)] = fat_bytes

    output_path.parent.mkdir(parents=True, exist_ok=True)
    output_path.write_bytes(image)


if __name__ == "__main__":
    main()
