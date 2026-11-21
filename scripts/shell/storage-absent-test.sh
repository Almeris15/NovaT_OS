#!/usr/bin/env bash
# K1 optional-storage boot test.
#
# Boots from a BIOS-visible virtio disk while exposing no IDE device. The kernel
# has no virtio block driver, ATA IDENTIFY is skipped, and the boot status must
# mark storage optional/failed while the rest of the system reaches the shell.
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
build_dir="${BUILD_DIR:-build/storage}"
if [[ "$build_dir" != /* ]]; then build_dir="$repo_root/$build_dir"; fi
img_path="${OS_IMG:-$build_dir/os.img}"
if [[ "$img_path" != /* ]]; then img_path="$repo_root/$img_path"; fi
log_dir="$build_dir/log"
serial_log="$log_dir/serial.log"
qemu_log="$log_dir/qemu-storage.log"
qemu_cmd="${QEMU:-qemu-system-x86_64}"
timeout_seconds="${STORAGE_TEST_TIMEOUT_SECONDS:-90}"
memory_size="${SMOKE_MEMORY:-128M}"
qemu_pid=""

if [[ ! "$timeout_seconds" =~ ^[1-9][0-9]*$ ]]; then
  echo "[storage-absent-test] Invalid STORAGE_TEST_TIMEOUT_SECONDS: $timeout_seconds" >&2
  exit 2
fi
if [[ ! -f "$img_path" ]]; then
  echo "[storage-absent-test] OS image not found: $img_path" >&2
  exit 2
fi
if [[ ! -x "$qemu_cmd" ]] && ! command -v "$qemu_cmd" >/dev/null 2>&1; then
  echo "[storage-absent-test] QEMU executable not found: $qemu_cmd" >&2
  exit 2
fi

mkdir -p "$log_dir"
: > "$serial_log"
{
  echo "Profile: SeaBIOS, pc, TCG, virtio boot disk/no IDE, $memory_size RAM"
  "$qemu_cmd" --version | head -n 1
  echo "Command: $qemu_cmd -machine pc -accel tcg -drive if=virtio,format=raw,file=$img_path -boot c -m $memory_size -display none -monitor none -serial file:$serial_log -no-reboot"
} > "$qemu_log"

cleanup() {
  if [[ -n "$qemu_pid" ]] && kill -0 "$qemu_pid" 2>/dev/null; then
    kill "$qemu_pid" 2>/dev/null || true
    wait "$qemu_pid" 2>/dev/null || true
  fi
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

"$qemu_cmd" \
  -machine pc \
  -accel tcg \
  -drive "if=virtio,format=raw,file=$img_path" \
  -boot c -m "$memory_size" \
  -display none -monitor none \
  -serial "file:$serial_log" \
  -no-reboot >> "$qemu_log" 2>&1 &
qemu_pid=$!

declare -a required_markers=(
  '[ata] storage absent'
  '[init] subsystem storage: optional failed'
  '[init] subsystem vfs: required ready'
  '[init] subsystem timer: required ready'
  '[shell] ready'
)

declare -a seen_markers=()

check_marker() {
  local marker="$1"
  if grep -Fq "$marker" "$serial_log"; then
    for s in "${seen_markers[@]}"; do
      [[ "$s" == "$marker" ]] && return 0
    done
    seen_markers+=("$marker")
    return 0
  fi
  return 1
}

deadline=$((SECONDS + timeout_seconds))
while (( SECONDS < deadline )); do
  for m in "${required_markers[@]}"; do
    check_marker "$m" || true
  done

  if grep -Eiq 'panic|triple fault|fatal exception|===EXC_START===' "$serial_log" "$qemu_log"; then
    echo "[storage-absent-test] FAIL: panic or fatal exception detected." >&2
    tail -n 80 "$serial_log" >&2 || true
    exit 1
  fi

  if [[ ${#seen_markers[@]} -eq ${#required_markers[@]} ]]; then
    sleep 1
    process_state="$(ps -o stat= -p "$qemu_pid" 2>/dev/null || true)"
    if [[ -z "$process_state" || "$process_state" == Z* ]]; then
      echo "[storage-absent-test] FAIL: QEMU exited after reaching the shell." >&2
      exit 1
    fi
    echo "[storage-absent-test] PASS: shell reached with storage absent."
    for s in "${seen_markers[@]}"; do
      echo "    - $s"
    done
    echo "[storage-absent-test] QEMU profile and serial log: $qemu_log, $serial_log"
    exit 0
  fi

  process_state="$(ps -o stat= -p "$qemu_pid" 2>/dev/null || true)"
  if [[ -z "$process_state" || "$process_state" == Z* ]]; then
    wait "$qemu_pid" || true
    echo "[storage-absent-test] FAIL: QEMU exited before all markers observed." >&2
    break
  fi
  sleep 0.1
done

echo "[storage-absent-test] FAIL: timed out after ${timeout_seconds}s." >&2
tail -n 80 "$serial_log" >&2 || true
exit 1
