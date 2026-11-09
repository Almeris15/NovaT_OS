#!/usr/bin/env bash
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
build_dir="${BUILD_DIR:-build}"
if [[ "$build_dir" != /* ]]; then build_dir="$repo_root/$build_dir"; fi
img_path="${OS_IMG:-$build_dir/os.img}"
if [[ "$img_path" != /* ]]; then img_path="$repo_root/$img_path"; fi
kernel_bin="${KERNEL_BIN:-$build_dir/kernel.bin}"
if [[ "$kernel_bin" != /* ]]; then kernel_bin="$repo_root/$kernel_bin"; fi
qemu_cmd="${QEMU:-qemu-system-x86_64}"
log_dir="$build_dir/log"
temp_dir=""
qemu_pid=""

if [[ ! -f "$img_path" || ! -f "$kernel_bin" ]]; then
  echo "[bootloader-test] Image or kernel binary not found." >&2
  exit 2
fi
if [[ ! -x "$qemu_cmd" ]] && ! command -v "$qemu_cmd" >/dev/null 2>&1; then
  echo "[bootloader-test] QEMU executable not found: $qemu_cmd" >&2
  exit 2
fi

mkdir -p "$log_dir"
temp_dir="$(mktemp -d "$build_dir/boot-tests.XXXXXX")"

cleanup() {
  if [[ -n "$qemu_pid" ]] && kill -0 "$qemu_pid" 2>/dev/null; then
    kill "$qemu_pid" 2>/dev/null || true
    wait "$qemu_pid" 2>/dev/null || true
  fi
  if [[ -n "$temp_dir" ]]; then
    rm -rf -- "$temp_dir"
  fi
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

run_rejection_case() {
  local name="$1"
  local image="$2"
  local expected="$3"
  local serial_log="$log_dir/bootloader-$name.serial.log"
  local qemu_log="$log_dir/bootloader-$name.qemu.log"

  : > "$serial_log"
  "$qemu_cmd" \
    -machine pc -accel tcg -cpu qemu64 \
    -drive "if=ide,media=disk,format=raw,file=$image" \
    -boot c -m 32M -display none -monitor none \
    -serial "file:$serial_log" -no-reboot > "$qemu_log" 2>&1 &
  qemu_pid=$!

  local deadline=$((SECONDS + 10))
  while (( SECONDS < deadline )); do
    if grep -Fq "$expected" "$serial_log"; then
      kill "$qemu_pid" 2>/dev/null || true
      wait "$qemu_pid" 2>/dev/null || true
      qemu_pid=""
      echo "[bootloader-test] PASS: $name rejected with '$expected'."
      return 0
    fi
    local state
    state="$(ps -o stat= -p "$qemu_pid" 2>/dev/null || true)"
    if [[ -z "$state" || "$state" == Z* ]]; then
      wait "$qemu_pid" 2>/dev/null || true
      qemu_pid=""
      break
    fi
    sleep 0.1
  done

  echo "[bootloader-test] FAIL: $name did not report '$expected'." >&2
  tail -n 40 "$serial_log" >&2 || true
  tail -n 40 "$qemu_log" >&2 || true
  return 1
}

kernel_bytes="$(wc -c < "$kernel_bin")"
kernel_sectors=$(((kernel_bytes + 511) / 512))

dd if="$img_path" of="$temp_dir/stage1-only.img" bs=512 count=1 status=none
run_rejection_case stage1-short-read "$temp_dir/stage1-only.img" "Disk error!"

short_disk_sectors=$((10 + kernel_sectors - 1))
dd if="$img_path" of="$temp_dir/short-disk.img" bs=512 count="$short_disk_sectors" status=none
run_rejection_case insufficient-capacity "$temp_dir/short-disk.img" "Disk too small"

cp "$img_path" "$temp_dir/bad-kernel-signature.img"
printf '\0' | dd of="$temp_dir/bad-kernel-signature.img" bs=1 seek=5120 conv=notrunc status=none
run_rejection_case bad-kernel-signature "$temp_dir/bad-kernel-signature.img" "Kernel signature or version is invalid"

echo "[bootloader-test] All rejection cases passed."
