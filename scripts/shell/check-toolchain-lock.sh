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
trap 'rm -f "$tmp"' EXIT

bash "$repo_root/scripts/shell/tool-versions.sh" > "$tmp"

if ! diff -u "$lock" "$tmp"; then
    echo "[toolchain] ERROR: toolchain drift detected." >&2
    echo "[toolchain] The pinned base image or installed packages changed." >&2
    echo "[toolchain] Review the change, then regenerate toolchain.lock deliberately." >&2
    exit 1
fi

echo "[toolchain] PASS: toolchain matches $lock"
