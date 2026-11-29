#!/usr/bin/env python3
import struct
import sys
from pathlib import Path


def main():
    if len(sys.argv) != 2:
        raise SystemExit("usage: finalize-efi-image.py BOOTX64.EFI")
    path = Path(sys.argv[1])
    image = bytearray(path.read_bytes())
    if image[:2] != b"MZ":
        raise SystemExit("missing DOS/PE signature")
    pe_offset = struct.unpack_from("<I", image, 0x3C)[0]
    if image[pe_offset:pe_offset + 4] != b"PE\0\0":
        raise SystemExit("missing PE signature")
    optional_size = struct.unpack_from("<H", image, pe_offset + 20)[0]
    optional = pe_offset + 24
    if optional_size < 112 or struct.unpack_from("<H", image, optional)[0] != 0x20B:
        raise SystemExit("expected a PE32+ image")
    directory_count = struct.unpack_from("<I", image, optional + 108)[0]
    if directory_count < 2:
        raise SystemExit("PE image has no import directory entry")
    import_directory = optional + 112 + 8
    import_rva, import_size = struct.unpack_from("<II", image, import_directory)
    if import_rva and import_size:
        section_count = struct.unpack_from("<H", image, pe_offset + 6)[0]
        section_table = optional + optional_size
        import_contents = None
        for index in range(section_count):
            section = section_table + index * 40
            virtual_size, virtual_address, raw_size, raw_offset = struct.unpack_from(
                "<IIII", image, section + 8)
            if virtual_address <= import_rva < virtual_address + max(virtual_size, raw_size):
                offset = raw_offset + import_rva - virtual_address
                import_contents = image[offset:offset + import_size]
                break
        if import_contents is None or any(import_contents):
            raise SystemExit("EFI application unexpectedly contains imports")
    struct.pack_into("<II", image, import_directory, 0, 0)

    # Drop the COFF symbol and string table the linker appends after the last
    # section. Firmware never loads it, but sbsign only covers the PE image, so
    # leaving it in produces a signed loader with unauthenticated trailing bytes
    # ("gaps between PE/COFF sections").
    section_count = struct.unpack_from("<H", image, pe_offset + 6)[0]
    section_table = optional + optional_size
    image_end = 0
    for index in range(section_count):
        section = section_table + index * 40
        raw_size, raw_offset = struct.unpack_from("<II", image, section + 16)
        if raw_size:
            image_end = max(image_end, raw_offset + raw_size)
    if image_end and image_end < len(image):
        del image[image_end:]
    struct.pack_into("<II", image, pe_offset + 8, 0, 0)

    path.write_bytes(image)


if __name__ == "__main__":
    main()
