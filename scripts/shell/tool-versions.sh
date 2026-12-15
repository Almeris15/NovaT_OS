#!/usr/bin/env bash
# Print the release toolchain versions in a stable key=value format.
# The output of this script is compared against toolchain.lock in CI.
set -euo pipefail

QEMU=${QEMU:-qemu-system-x86_64}
CC=${CC:-gcc}
LD=${LD:-ld}
OBJCOPY=${OBJCOPY:-objcopy}
AS=${AS:-nasm}
PYTHON=${PYTHON:-python3}
OVMF=${OVMF:-/usr/share/qemu/OVMF.fd}

first_line() {
    local cmd="$1"
    if command -v "$cmd" >/dev/null 2>&1; then
        "$cmd" --version 2>&1 | head -n 1
    else
        printf 'missing'
    fi
}

printf 'gcc=%s\n' "$(first_line "$CC")"
printf 'ld=%s\n' "$(first_line "$LD")"
printf 'objcopy=%s\n' "$(first_line "$OBJCOPY")"
printf 'nasm=%s\n' "$(first_line "$AS")"
printf 'qemu=%s\n' "$(first_line "$QEMU")"
printf 'python3=%s\n' "$(first_line "$PYTHON")"

# The apt source snapshot is part of the pinned build environment. It is
# written into the image by the Dockerfile and omitted on an unpinned host so
# local toolchain checks still compare the installed tools.
SNAPSHOT_FILE=${NOVATOS_APT_SNAPSHOT_FILE:-/etc/novatos/apt-snapshot}
if [[ -r "$SNAPSHOT_FILE" ]]; then
    printf 'apt_snapshot=%s\n' "$(head -n 1 "$SNAPSHOT_FILE" | tr -d '[:space:]')"
fi

if [[ -r "$OVMF" ]] && command -v sha256sum >/dev/null 2>&1; then
    printf 'ovmf_sha256=%s\n' "$(sha256sum "$OVMF" | awk '{print $1}')"
elif [[ -r "$OVMF" ]]; then
    printf 'ovmf_sha256=unavailable\n'
else
    printf 'ovmf_sha256=missing\n'
fi
