#!/usr/bin/env bash
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
build_dir="${BUILD_DIR:-build}"
if [[ "$build_dir" != /* ]]; then build_dir="$repo_root/$build_dir"; fi
img_path="${OS_IMG:-$build_dir/os.img}"
if [[ "$img_path" != /* ]]; then img_path="$repo_root/$img_path"; fi

QEMU_BIN="${QEMU:-}"
if [[ -z "$QEMU_BIN" && -x "$repo_root/../qemu/build/qemu-system-x86_64" ]]; then
  QEMU_BIN="$repo_root/../qemu/build/qemu-system-x86_64"
elif [[ -z "$QEMU_BIN" ]]; then
  QEMU_BIN="$(command -v qemu-system-x86_64 || true)"
fi
if [[ -z "$QEMU_BIN" || ! -x "$QEMU_BIN" ]]; then
  echo "[RUN-SERIAL] QEMU executable not found: ${QEMU:-qemu-system-x86_64}" >&2
  exit 1
fi
QEMU_FLAGS_ARG="${QEMU_FLAGS:--cpu qemu64 -drive if=ide,media=disk,format=raw,file=$img_path -boot c -m 128M}"

mkdir -p "$build_dir/log"

echo "[RUN-SERIAL] Launching QEMU with serial output..." | tee -a "$build_dir/log/build.log"
echo "[RUN-SERIAL] Press Ctrl+A then X to exit" | tee -a "$build_dir/log/build.log"
echo "[RUN-SERIAL] Note: OS uses VGA text mode, serial output may be limited" | tee -a "$build_dir/log/build.log"
echo "========================================" | tee -a "$build_dir/log/build.log"

# Use a clean environment similar to the Makefile's previous invocation
LC_ALL=C /usr/bin/env -i PATH=/usr/bin:/bin TERM="${TERM:-dumb}" "$QEMU_BIN" $QEMU_FLAGS_ARG -display none -serial file:"$build_dir/log/serial.log" -no-reboot -d int -D "$build_dir/log/qemu_debug.log"

echo "[RUN-SERIAL] QEMU exited; serial output is available at $build_dir/log/serial.log"