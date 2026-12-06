#!/usr/bin/env python3
"""Build the small read-only user-program archive embedded in the OS image.

Format (little-endian, version 1):

    offset  size  field
    0       4     magic "NVA1"
    4       2     version (1)
    6       2     entry count
    8       4     CRC-32 of everything after this header
    12      ...   entries

Each entry is:

    u16 name_len
    u16 flags (reserved, 0)
    u32 data_len
    name[name_len]  (no terminating NUL; '/'-separated, no leading '/')
    data[data_len]
    zero padding to the next 8-byte boundary from the start of the archive

The kernel parser (kernel/exec/prog_archive.c) validates the magic, version,
CRC, and every length before registering entries under /bin.
"""

import argparse
import struct
import sys
import zlib

MAGIC = b"NVA1"
VERSION = 1
HEADER = struct.Struct("<4sHHI")
ENTRY = struct.Struct("<HHI")
ALIGN = 8


def parse_file_arg(value):
    if "=" not in value:
        raise argparse.ArgumentTypeError(
            "expected NAME=PATH, for example bin/hello=user_prog/build/hello"
        )
    name, path = value.split("=", 1)
    name = name.strip().lstrip("/")
    if not name or name.startswith("/") or ".." in name.split("/"):
        raise argparse.ArgumentTypeError(f"invalid archive name: {name!r}")
    if not path:
        raise argparse.ArgumentTypeError(f"missing source path for {name!r}")
    return name, path


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", "-o", required=True, help="output archive path")
    parser.add_argument(
        "--file",
        "-f",
        action="append",
        type=parse_file_arg,
        default=[],
        metavar="NAME=PATH",
        help="add a file to the archive (repeatable)",
    )
    args = parser.parse_args(argv)

    if not args.file:
        parser.error("at least one --file NAME=PATH entry is required")

    seen = set()
    payload = bytearray()
    for name, path in args.file:
        if name in seen:
            parser.error(f"duplicate archive entry: {name}")
        seen.add(name)
        with open(path, "rb") as handle:
            data = handle.read()
        name_bytes = name.encode("utf-8")
        if len(name_bytes) > 0xFFFF:
            parser.error(f"archive name too long: {name}")
        if len(data) > 0xFFFFFFFF:
            parser.error(f"file too large for archive: {path}")
        payload += ENTRY.pack(len(name_bytes), 0, len(data))
        payload += name_bytes
        payload += data
        # Align the next entry on an 8-byte boundary measured from the start of
        # the whole archive (the 12-byte global header included), matching the
        # kernel parser's absolute offset arithmetic.
        while (len(payload) + HEADER.size) % ALIGN:
            payload.append(0)

    if len(args.file) > 0xFFFF:
        parser.error("too many archive entries")

    header = HEADER.pack(MAGIC, VERSION, len(args.file), zlib.crc32(payload) & 0xFFFFFFFF)
    with open(args.output, "wb") as handle:
        handle.write(header)
        handle.write(payload)

    print(
        f"[user-archive] wrote {args.output}: {len(args.file)} entries, "
        f"{len(header) + len(payload)} bytes"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
