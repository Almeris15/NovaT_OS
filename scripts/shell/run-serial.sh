#!/usr/bin/env bash
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
build_dir="$repo_root/build"

QEMU_BIN="${QEMU:-/usr/bin/qemu-system-x86_64}"
QEMU_FLAGS_ARG="${QEMU_FLAGS:--cpu qemu64 -drive if=ide,media=disk,format=raw,file=$build_dir/os.img -boot c -m 128M}"

mkdir -p "$build_dir"

echo "[RUN-SERIAL] Launching QEMU with serial output..." | tee -a "$build_dir/log/build.log"
echo "[RUN-SERIAL] Press Ctrl+A then X to exit" | tee -a "$build_dir/log/build.log"
echo "[RUN-SERIAL] Note: OS uses VGA text mode, serial output may be limited" | tee -a "$build_dir/log/build.log"
echo "========================================" | tee -a "$build_dir/log/build.log"

# Use a clean environment similar to the Makefile's previous invocation
LC_ALL=C /usr/bin/env -i PATH=/usr/bin:/bin TERM="$TERM" "$QEMU_BIN" $QEMU_FLAGS_ARG -display none -serial file:"$build_dir/log/serial.log" -no-reboot -d int -D "$build_dir/log/qemu_debug.log"

echo "[RUN-SERIAL] QEMU exited; serial output is available at $build_dir/log/serial.log"