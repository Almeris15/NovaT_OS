#!/usr/bin/env python3

from pathlib import Path
import re
import sys


ROOT = Path(__file__).resolve().parents[2]
KERNEL = ROOT / "kernel"
INCLUDE_ROOTS = [
    KERNEL,
    KERNEL / "include",
    KERNEL / "include" / "arch" / "x86_64",
    KERNEL / "include" / "lib",
    KERNEL / "include" / "task",
    KERNEL / "include" / "drivers",
    KERNEL / "include" / "mm",
    KERNEL / "include" / "fs",
    KERNEL / "include" / "exec",
    KERNEL / "include" / "capability",
    KERNEL / "include" / "debug",
    KERNEL / "include" / "shell",
    KERNEL / "include" / "ipc",
    KERNEL / "mm",
    KERNEL / "task",
    KERNEL / "fs",
    KERNEL / "fs" / "btrfs",
    KERNEL / "drivers",
    KERNEL / "exec",
    KERNEL / "lib",
    KERNEL / "init",
    KERNEL / "arch" / "x86_64",
    KERNEL / "shell",
    KERNEL / "ipc",
]


def resolve_local_include(name: str, source: Path) -> bool:
    candidates = [source.parent / name]
    candidates.extend(root / name for root in INCLUDE_ROOTS)
    return any(candidate.is_file() for candidate in candidates)


def main() -> int:
    failures = []
    include_re = re.compile(r'^\s*#\s*include\s*[<"]([^>"]+)[>"]', re.MULTILINE)

    sources = sorted(KERNEL.rglob("*"))
    for source in sources:
        if source.suffix not in {".c", ".h", ".S", ".asm"}:
            continue
        if not source.is_file():
            continue
        text = source.read_text(encoding="utf-8", errors="replace")
        for name in include_re.findall(text):
            if name.startswith(("stddef.h", "stdint.h", "limits.h", "stdarg.h",
                                "stdbool.h", "stdio.h", "stdlib.h", "string.h")):
                continue
            if not resolve_local_include(name, source):
                failures.append(f"{source.relative_to(ROOT)}: unresolved {name}")

    if failures:
        print("[headers] unresolved local includes:")
        print("\n".join(f"  {failure}" for failure in failures))
        return 1

    print("[headers] all local includes resolve")
    return 0


if __name__ == "__main__":
    sys.exit(main())
