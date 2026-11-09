#!/usr/bin/env python3
import struct
import sys
from pathlib import Path


def parse_elf_relocations(path):
    data = path.read_bytes()
    if data[:6] != b"\x7fELF\x02\x01":
        raise SystemExit("expected a little-endian ELF64 object")
    section_offset = struct.unpack_from("<Q", data, 40)[0]
    section_entry_size = struct.unpack_from("<H", data, 58)[0]
    section_count = struct.unpack_from("<H", data, 60)[0]
    names_index = struct.unpack_from("<H", data, 62)[0]

    def section_header(index):
        offset = section_offset + index * section_entry_size
        return struct.unpack_from("<IIQQQQIIQQ", data, offset)

    names_header = section_header(names_index)
    names = data[names_header[4]:names_header[4] + names_header[5]]
    headers = [section_header(i) for i in range(section_count)]
    section_names = [
        names[header[0]:].split(b"\0", 1)[0].decode("ascii")
        for header in headers
    ]
    relocations = {}
    section_sizes = {}
    for index, header in enumerate(headers):
        if section_names[index] in (".text", ".data", ".bss", ".rodata"):
            section_sizes[section_names[index]] = header[5]
        if header[1] != 4 or header[7] == 0:
            continue
        symbol_header = headers[header[6]]
        string_header = headers[symbol_header[6]]
        strings = data[string_header[4]:string_header[4] + string_header[5]]
        symbols = []
        for offset in range(
            symbol_header[4], symbol_header[4] + symbol_header[5],
            symbol_header[9],
        ):
            name_offset, info, other, section_index, value, size = struct.unpack_from(
                "<IBBHQQ", data, offset)
            name = strings[name_offset:].split(b"\0", 1)[0].decode("ascii")
            symbols.append((name, info, section_index, value))
        target_section = section_names[header[7]]
        if target_section != ".text":
            continue
        for offset in range(header[4], header[4] + header[5], header[9]):
            relocation_offset, info, addend = struct.unpack_from(
                "<QQq", data, offset)
            symbol_index = info >> 32
            relocation_type = info & 0xFFFFFFFF
            if relocation_type != 2:
                raise SystemExit("expected only R_X86_64_PC32 EFI relocations")
            symbol = symbols[symbol_index]
            relocations[relocation_offset] = (symbol, addend)
    if not relocations:
        raise SystemExit("no EFI relocation records found in ELF object")
    return relocations, section_sizes, section_names


def main():
    if len(sys.argv) != 3:
        raise SystemExit("usage: fix-efi-object-relocs.py ELF_OBJECT COFF_OBJECT")
    # GNU objcopy loses ELF section targets and RELA addends when making PE COFF.
    elf_relocations, section_sizes, elf_section_names = parse_elf_relocations(
        Path(sys.argv[1]))
    path = Path(sys.argv[2])
    data = bytearray(path.read_bytes())
    if len(data) < 20 or struct.unpack_from("<H", data, 0)[0] != 0x8664:
        raise SystemExit("expected an x86-64 COFF object")

    section_count = struct.unpack_from("<H", data, 2)[0]
    symbol_table = struct.unpack_from("<I", data, 8)[0]
    symbol_count = struct.unpack_from("<I", data, 12)[0]
    optional_header_size = struct.unpack_from("<H", data, 16)[0]
    section_table = 20 + optional_header_size
    sections = {}
    for index in range(section_count):
        header = section_table + index * 40
        if header + 40 > len(data):
            raise SystemExit("truncated COFF section table")
        raw_name = bytes(data[header:header + 8]).split(b"\0", 1)[0]
        name = raw_name.decode("ascii")
        sections[name] = (index + 1, header,
                          struct.unpack_from("<I", data, header + 20)[0])

    string_table = symbol_table + symbol_count * 18
    if string_table + 4 > len(data):
        raise SystemExit("truncated COFF symbol table")
    string_table_size = struct.unpack_from("<I", data, string_table)[0]
    if string_table + string_table_size > len(data):
        raise SystemExit("truncated COFF string table")
    strings = bytes(data[string_table:string_table + string_table_size])

    symbols = {}
    symbol_index = 0
    offset = symbol_table
    while symbol_index < symbol_count:
        name_bytes = bytes(data[offset:offset + 8])
        if name_bytes[:4] == b"\0\0\0\0":
            name_offset = struct.unpack_from("<I", name_bytes, 4)[0]
            name = strings[name_offset:].split(b"\0", 1)[0].decode("ascii")
        else:
            name = name_bytes.split(b"\0", 1)[0].decode("ascii")
        auxiliary_count = data[offset + 17]
        symbols[name] = symbol_index
        symbol_index += 1 + auxiliary_count
        offset += 18 * (1 + auxiliary_count)

    section_symbols = {}
    extra_symbols = bytearray()
    for _, (elf_symbol, _) in elf_relocations.items():
        _, info, target_index, _ = elf_symbol
        if info & 0xF == 3:
            target_name = elf_section_names[target_index]
            if target_name not in sections:
                raise SystemExit(f"missing COFF section {target_name}")
            section_number, header, _ = sections[target_name]
            if target_name not in section_symbols:
                index = symbol_count + len(extra_symbols) // 18
                name = target_name.encode("ascii")
                if len(name) > 8:
                    raise SystemExit("COFF section name is too long")
                entry = bytearray(18)
                entry[:len(name)] = name
                struct.pack_into("<H", entry, 12, section_number)
                entry[16] = 3
                entry[17] = 1
                auxiliary = bytearray(18)
                struct.pack_into(
                    "<I", auxiliary, 0, section_sizes.get(target_name, 0))
                extra_symbols.extend(entry)
                extra_symbols.extend(auxiliary)
                section_symbols[target_name] = index

    section_relocations = {}
    for name, (_, header, _) in sections.items():
        relocation_offset = struct.unpack_from("<I", data, header + 24)[0]
        relocation_count = struct.unpack_from("<H", data, header + 32)[0]
        for index in range(relocation_count):
            record = relocation_offset + index * 10
            if record + 10 > len(data):
                raise SystemExit("truncated COFF relocation table")
            offset = struct.unpack_from("<I", data, record)[0]
            section_relocations[(name, offset)] = record

    converted = set()
    for relocation_offset, (elf_symbol, addend) in elf_relocations.items():
        record = section_relocations.get((".text", relocation_offset))
        if record is None:
            raise SystemExit(f"COFF relocation missing at .text+0x{relocation_offset:x}")
        symbol_name, info, target_index, _ = elf_symbol
        if info & 0xF == 3:
            target_name = elf_section_names[target_index]
            target_symbol = section_symbols[target_name]
        else:
            target_symbol = symbols.get(symbol_name)
            if target_symbol is None:
                raise SystemExit(f"COFF symbol not found: {symbol_name}")
        struct.pack_into("<I", data, record + 4, target_symbol)
        struct.pack_into("<H", data, record + 8, 0x0004)
        displacement_addend = addend + 4
        if not -(1 << 31) <= displacement_addend < (1 << 31):
            raise SystemExit("PC-relative relocation addend is out of range")
        text_raw_offset = sections[".text"][2]
        struct.pack_into("<i", data, text_raw_offset + relocation_offset,
                         displacement_addend)
        converted.add(relocation_offset)

    if len(converted) != len(section_relocations):
        raise SystemExit("unexpected COFF relocations not represented in ELF")
    old_string_table = bytes(data[string_table:])
    data = data[:string_table] + extra_symbols + old_string_table
    struct.pack_into("<I", data, 12, symbol_count + len(extra_symbols) // 18)
    path.write_bytes(data)


if __name__ == "__main__":
    main()
