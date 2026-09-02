#!/usr/bin/env bash
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
img_path="$repo_root/build/os.img"

if [[ ! -f "$img_path" ]]; then
  echo "[qemu-debug] Image not found: $img_path"
  echo "[qemu-debug] Run 'make' or the build script first."
  exit 1
fi

qemu_cmd=""
if command -v qemu-system-x86_64 >/dev/null 2>&1; then
  qemu_cmd="qemu-system-x86_64"
elif command -v qemu-system-i386 >/dev/null 2>&1; then
  qemu_cmd="qemu-system-i386"
  echo "[qemu-debug] Warning: using qemu-system-i386; 64-bit features may be limited."
else
  echo "[qemu-debug] QEMU not found. Install qemu-system-x86_64."
  exit 1
fi

serial_log="$repo_root/build/log/serial.log"
mkdir -p "$repo_root/build/log"
: > "$serial_log"

echo "[qemu-debug] Launching QEMU paused, waiting for GDB on tcp:1234"
exec "$qemu_cmd" \
  -cpu qemu64 \
  -drive format=raw,file="$img_path" \
  -m 512 \
  -S -gdb tcp::1234 \
  -serial file:"$serial_log" \
  -display none \
  -no-reboot
