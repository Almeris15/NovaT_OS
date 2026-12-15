#!/usr/bin/env bash
# Fail if the current toolchain differs from toolchain.lock.
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
lock="${1:-$repo_root/toolchain.lock}"

if [[ ! -f "$lock" ]]; then
    echo "[toolchain] ERROR: lock file not found: $lock" >&2
    echo "[toolchain] Generate it with: make toolchain-lock" >&2
    exit 1
fi

tmp="$(mktemp)"
compare_lock="$lock"
filtered_lock=""
if [[ ! -r "${NOVATOS_APT_SNAPSHOT_FILE:-/etc/novatos/apt-snapshot}" ]]; then
    # An unpinned host cannot report the image's apt snapshot. Compare the
    # installed tools and leave the snapshot pin to the pinned container/CI.
    filtered_lock="$tmp.lock"
    grep -v '^apt_snapshot=' "$lock" > "$filtered_lock" || true
    compare_lock="$filtered_lock"
    echo "[toolchain] note: not inside the pinned image; apt_snapshot is not compared" >&2
fi
cleanup() {
    rm -f "$tmp"
    if [[ -n "$filtered_lock" ]]; then
        rm -f "$filtered_lock"
    fi
}
trap cleanup EXIT

bash "$repo_root/scripts/shell/tool-versions.sh" > "$tmp"

if ! diff -u "$compare_lock" "$tmp"; then
    echo "[toolchain] ERROR: toolchain drift detected." >&2
    echo "[toolchain] The pinned base image or installed packages changed." >&2
    echo "[toolchain] Review the change, then regenerate toolchain.lock deliberately." >&2
    exit 1
fi

echo "[toolchain] PASS: toolchain matches $lock"
