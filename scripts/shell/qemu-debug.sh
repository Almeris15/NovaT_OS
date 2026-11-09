#!/usr/bin/env bash
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
build_dir="${BUILD_DIR:-build}"
if [[ "$build_dir" != /* ]]; then build_dir="$repo_root/$build_dir"; fi
img_path="${OS_IMG:-$build_dir/os.img}"
if [[ "$img_path" != /* ]]; then img_path="$repo_root/$img_path"; fi

if [[ ! -f "$img_path" ]]; then
  echo "[qemu-debug] Image not found: $img_path"
  echo "[qemu-debug] Run 'make' or the build script first."
  exit 1
fi

qemu_cmd="${QEMU:-}"
if [[ -z "$qemu_cmd" && -x "$repo_root/../qemu/build/qemu-system-x86_64" ]]; then
  qemu_cmd="$repo_root/../qemu/build/qemu-system-x86_64"
elif [[ -z "$qemu_cmd" ]] && command -v qemu-system-x86_64 >/dev/null 2>&1; then
  qemu_cmd="qemu-system-x86_64"
elif [[ -z "$qemu_cmd" ]] && command -v qemu-system-i386 >/dev/null 2>&1; then
  qemu_cmd="qemu-system-i386"
  echo "[qemu-debug] Warning: using qemu-system-i386; 64-bit features may be limited."
elif [[ -z "$qemu_cmd" ]]; then
  echo "[qemu-debug] QEMU not found. Install qemu-system-x86_64."
  exit 1
fi
if [[ ! -x "$qemu_cmd" ]] && ! command -v "$qemu_cmd" >/dev/null 2>&1; then
  echo "[qemu-debug] QEMU executable not found: $qemu_cmd" >&2
  exit 1
fi

serial_log="$build_dir/log/serial.log"
mkdir -p "$build_dir/log"
: > "$serial_log"

echo "[qemu-debug] Launching QEMU paused, waiting for GDB on tcp:1234"
exec "$qemu_cmd" \
  -cpu qemu64 \
  -drive "if=ide,media=disk,format=raw,file=$img_path" \
  -m 512 \
  -S -gdb tcp::1234 \
  -serial file:"$serial_log" \
  -display none \
  -no-reboot
