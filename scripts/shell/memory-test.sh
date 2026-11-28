#!/usr/bin/env bash
# K0 memory-hardening fault-injection test.
#
# Boots the MEMORY_TEST image on SeaBIOS pc with SMEP exposed. The kernel runs
# its allocator self-test, then the embedded ring-3 mtest program exercises
# invalid user faults, NX/W^X policy, duplicate release, and controlled OOM.
# The script requires every pass marker and rejects any panic or FAILED marker.
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
build_dir="${BUILD_DIR:-build/memory}"
if [[ "$build_dir" != /* ]]; then build_dir="$repo_root/$build_dir"; fi
img_path="${OS_IMG:-$build_dir/os.img}"
if [[ "$img_path" != /* ]]; then img_path="$repo_root/$img_path"; fi
log_dir="$build_dir/log"
serial_log="$log_dir/serial.log"
qemu_log="$log_dir/qemu-memory.log"
qemu_cmd="${QEMU:-qemu-system-x86_64}"
timeout_seconds="${MEMORY_TEST_TIMEOUT_SECONDS:-120}"
memory_size="${MEMORY_TEST_MEMORY:-64M}"
cpu_model="${MEMORY_TEST_CPU:-qemu64,+smep}"
qemu_pid=""

if [[ ! "$timeout_seconds" =~ ^[1-9][0-9]*$ ]]; then
  echo "[memory-test] Invalid MEMORY_TEST_TIMEOUT_SECONDS: $timeout_seconds" >&2
  exit 2
fi
if [[ ! "$memory_size" =~ ^[1-9][0-9]*[KMG]$ ]]; then
  echo "[memory-test] Invalid MEMORY_TEST_MEMORY: $memory_size" >&2
  exit 2
fi
if [[ ! -f "$img_path" ]]; then
  echo "[memory-test] OS image not found: $img_path" >&2
  exit 2
fi
if [[ ! -x "$qemu_cmd" ]] && ! command -v "$qemu_cmd" >/dev/null 2>&1; then
  echo "[memory-test] QEMU executable not found: $qemu_cmd" >&2
  exit 2
fi

mkdir -p "$log_dir"
: > "$serial_log"
{
  echo "Profile: SeaBIOS, pc, TCG, $cpu_model, $memory_size RAM, IDE raw disk"
  "$qemu_cmd" --version | head -n 1
  echo "Command: $qemu_cmd -machine pc -accel tcg -cpu $cpu_model -drive if=ide,media=disk,format=raw,file=$img_path -boot c -m $memory_size -display none -monitor none -serial file:$serial_log -no-reboot"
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
  -cpu "$cpu_model" \
  -drive "if=ide,media=disk,format=raw,file=$img_path" \
  -boot c -m "$memory_size" \
  -display none -monitor none \
  -serial "file:$serial_log" \
  -no-reboot >> "$qemu_log" 2>&1 &
qemu_pid=$!

declare -a required_markers=(
  '[vmm] SMEP enabled'
  '[vmm] user W^X enforced'
  '[memtest] kernel frame double-free rejected'
  '[memtest] kernel reserved-frame free rejected'
  '[memtest] kernel invalid-frame free rejected'
  '[memtest] kernel heap OOM returned NULL'
  '[memtest] kernel heap duplicate free ignored'
  '[memtest] kernel heap reuse PASSED'
  '[memtest] kernel allocator self-test PASSED'
  '[memtest] user fault-injection suite start'
  '[memtest] guard page SIGSEGV PASSED'
  '[memtest] unmapped read SIGSEGV PASSED'
  '[memtest] kernel pointer SIGSEGV PASSED'
  '[memtest] syscall kernel pointer rejected PASSED'
  '[memtest] NX violation SIGSEGV PASSED'
  '[memtest] writable+executable mapping rejected PASSED'
  '[memtest] duplicate munmap and page reuse PASSED'
  '[memtest] mmap OOM returned MAP_FAILED PASSED'
  '[memtest] demand stack OOM SIGBUS PASSED'
  '[memtest] All memory-hardening tests PASSED'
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

all_seen() {
  for m in "${required_markers[@]}"; do
    local found=0
    for s in "${seen_markers[@]}"; do
      [[ "$s" == "$m" ]] && found=1 && break
    done
    [[ $found -eq 1 ]] || return 1
  done
  return 0
}

pass_if_stable() {
  sleep 0.2
  if grep -Eiq 'panic|triple fault|fatal exception|===EXC_START===' "$serial_log" "$qemu_log"; then
    echo "[memory-test] FAIL: panic or fatal exception detected." >&2
    exit 1
  fi
  process_state="$(ps -o stat= -p "$qemu_pid" 2>/dev/null || true)"
  if [[ -z "$process_state" || "$process_state" == Z* ]]; then
    echo "[memory-test] FAIL: QEMU exited after required markers appeared." >&2
    exit 1
  fi

  echo "[memory-test] PASS: memory-hardening fault-injection markers observed."
  for s in "${seen_markers[@]}"; do
    echo "    - $s"
  done
  echo "[memory-test] QEMU profile and serial log: $qemu_log, $serial_log"
  exit 0
}

deadline=$((SECONDS + timeout_seconds))
while (( SECONDS < deadline )); do
  for m in "${required_markers[@]}"; do
    check_marker "$m" || true
  done

  if grep -Eiq 'panic|triple fault|fatal exception|===EXC_START===' "$serial_log" "$qemu_log"; then
    echo "[memory-test] FAIL: panic or fatal exception detected." >&2
    tail -n 80 "$serial_log" >&2 || true
    break
  fi
  if grep -Eq '\[memtest\].* FAILED\r?$' "$serial_log"; then
    echo "[memory-test] FAIL: memory test failure marker observed." >&2
    grep -E '\[memtest\].* FAILED\r?$' "$serial_log" >&2 || true
    exit 1
  fi

  if all_seen; then
    pass_if_stable
  fi

  process_state="$(ps -o stat= -p "$qemu_pid" 2>/dev/null || true)"
  if [[ -z "$process_state" || "$process_state" == Z* ]]; then
    wait "$qemu_pid" || true
    echo "[memory-test] FAIL: QEMU exited before all markers observed." >&2
    break
  fi
  sleep 0.1
done

echo "[memory-test] FAIL: timed out after ${timeout_seconds}s." >&2
tail -n 80 "$serial_log" >&2 || true
exit 1
