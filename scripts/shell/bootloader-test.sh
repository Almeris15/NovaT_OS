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
  local memory="${4:-32M}"
  local serial_log="$log_dir/bootloader-$name.serial.log"
  local qemu_log="$log_dir/bootloader-$name.qemu.log"

  : > "$serial_log"
  "$qemu_cmd" \
    -machine pc -accel tcg -cpu qemu64 \
    -drive "if=ide,media=disk,format=raw,file=$image" \
    -boot c -m "$memory" -display none -monitor none \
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

# Map-injection cases patch the case id into the boot-sector marker. Verify the
# marker first so a layout change cannot silently make these cases no-ops.
injection_offset=$((0x1F4))
marker="$(dd if="$img_path" bs=1 skip=$((0x1F0)) count=4 status=none | od -An -tx1 | tr -d ' \n')"
if [[ "$marker" != "54455354" ]]; then
  echo "[bootloader-test] ERROR: boot injection marker not found in $img_path (got '$marker')." >&2
  exit 1
fi

make_injection_image() {
  local case_id="$1"
  local output="$2"
  cp "$img_path" "$output"
  printf "\\x$(printf '%02x' "$case_id")" |
    dd of="$output" bs=1 seek="$injection_offset" conv=notrunc status=none
}

make_injection_image 1 "$temp_dir/malformed-e820.img"
run_rejection_case malformed-e820 "$temp_dir/malformed-e820.img" \
  "[BOOT] E820 map unavailable or malformed"

make_injection_image 2 "$temp_dir/no-usable-memory.img"
run_rejection_case no-usable-memory "$temp_dir/no-usable-memory.img" \
  "[BOOT] Kernel memory is not usable RAM"

make_injection_image 3 "$temp_dir/oversized-kernel.img"
run_rejection_case oversized-kernel "$temp_dir/oversized-kernel.img" \
  "[BOOT] Disk too small or invalid sector size"

make_injection_image 4 "$temp_dir/reserved-overlap.img"
run_rejection_case reserved-overlap "$temp_dir/reserved-overlap.img" \
  "[boot] Kernel rejected unsafe boot parameters"

# 16 MiB is below the supported minimum and must be rejected by the kernel.
run_rejection_case low-memory-profile "$img_path" \
  "[boot] Insufficient usable memory" 16M

dd if="$img_path" of="$temp_dir/stage1-only.img" bs=512 count=1 status=none
run_rejection_case stage1-short-read "$temp_dir/stage1-only.img" "Disk error!"

short_disk_sectors=$((10 + kernel_sectors - 1))
dd if="$img_path" of="$temp_dir/short-disk.img" bs=512 count="$short_disk_sectors" status=none
run_rejection_case insufficient-capacity "$temp_dir/short-disk.img" "Disk too small"

cp "$img_path" "$temp_dir/bad-kernel-signature.img"
printf '\0' | dd of="$temp_dir/bad-kernel-signature.img" bs=1 seek=5120 conv=notrunc status=none
run_rejection_case bad-kernel-signature "$temp_dir/bad-kernel-signature.img" "Kernel signature or version is invalid"

echo "[bootloader-test] All rejection cases passed."
