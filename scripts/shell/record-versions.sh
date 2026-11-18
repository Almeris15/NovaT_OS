#!/usr/bin/env bash
# Record the environment and toolchain used for a test run.
# Writes build/log/versions.txt so test artifacts carry their provenance.
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
build_dir="${BUILD_DIR:-build}"
if [[ "$build_dir" != /* ]]; then
    build_dir="$repo_root/$build_dir"
fi
log_dir="$build_dir/log"
out="$log_dir/versions.txt"

QEMU=${QEMU:-qemu-system-x86_64}
OVMF=${OVMF:-/usr/share/qemu/OVMF.fd}
CC=${CC:-gcc}
LD=${LD:-ld}
OBJCOPY=${OBJCOPY:-objcopy}
AS=${AS:-nasm}

mkdir -p "$log_dir"

# Read-only git queries. safe.directory keeps provenance working when the build
# runs in a container as a different uid than the owner of the checkout.
git_read() {
    git -C "$repo_root" -c safe.directory="$repo_root" "$@"
}

git_dirty=unknown
if git_read rev-parse --is-inside-work-tree >/dev/null 2>&1; then
    if [[ -n "$(git_read status --porcelain 2>/dev/null)" ]]; then
        git_dirty=1
    else
        git_dirty=0
    fi
fi

{
    echo "# NovaT_OS test provenance"
    echo "recorded_at=$(date -u '+%Y-%m-%dT%H:%M:%SZ')"
    echo "test_target=${TEST_TARGET:-manual}"
    echo "git_commit=$(git_read rev-parse HEAD 2>/dev/null || echo unknown)"
    echo "git_dirty=$git_dirty"
    echo "kernel=$(uname -srm 2>/dev/null || echo unknown)"
    echo "qemu_path=$QEMU"
    echo "ovmf_path=$OVMF"
    echo "cc_path=$CC"
    echo "ld_path=$LD"
    echo "objcopy_path=$OBJCOPY"
    echo "as_path=$AS"
    echo ""
    echo "# Tool versions (compared with toolchain.lock in CI)"
    QEMU="$QEMU" OVMF="$OVMF" CC="$CC" LD="$LD" OBJCOPY="$OBJCOPY" AS="$AS" \
        bash "$repo_root/scripts/shell/tool-versions.sh"
} | tee "$out"

echo "[versions] Recorded $out"
