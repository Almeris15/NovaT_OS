#!/usr/bin/env bash
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
img_path="$repo_root/build/os.img"

if [[ ! -f "$img_path" ]]; then
  echo "[run] Image not found: $img_path"
  echo "[run] Run scripts/build.sh first."
  exit 1
fi

qemu_cmd=""
if command -v qemu-system-x86_64 >/dev/null 2>&1; then
  qemu_cmd="qemu-system-x86_64"
elif command -v qemu-system-i386 >/dev/null 2>&1; then
  qemu_cmd="qemu-system-i386"
  echo "[run] Warning: using qemu-system-i386; 64-bit features may be limited."
else
  echo "[run] QEMU not found. Install qemu-system-x86_64."
  exit 1
fi

echo "[run] Launching QEMU ($qemu_cmd) with 64-bit CPU support..."
exec "$qemu_cmd" -cpu qemu64 -drive format=raw,file="$img_path"
