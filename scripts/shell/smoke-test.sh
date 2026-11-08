#!/usr/bin/env bash
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
build_dir="${BUILD_DIR:-build}"
if [[ "$build_dir" != /* ]]; then build_dir="$repo_root/$build_dir"; fi
img_path="${OS_IMG:-$build_dir/os.img}"
if [[ "$img_path" != /* ]]; then img_path="$repo_root/$img_path"; fi
log_dir="$build_dir/log"
serial_log="$log_dir/serial.log"
qemu_log="$log_dir/qemu-smoke.log"
qemu_cmd="${QEMU:-qemu-system-x86_64}"
timeout_seconds="${SMOKE_TIMEOUT_SECONDS:-60}"
memory_size="${SMOKE_MEMORY:-128M}"
qemu_pid=""

if [[ ! "$timeout_seconds" =~ ^[1-9][0-9]*$ ]]; then
  echo "[smoke-test] Invalid SMOKE_TIMEOUT_SECONDS: $timeout_seconds" >&2
  exit 2
fi
if [[ ! "$memory_size" =~ ^[1-9][0-9]*[KMG]$ ]]; then
  echo "[smoke-test] Invalid SMOKE_MEMORY: $memory_size" >&2
  exit 2
fi
if [[ ! -f "$img_path" ]]; then
  echo "[smoke-test] OS image not found: $img_path" >&2
  exit 2
fi
if [[ ! -x "$qemu_cmd" ]] && ! command -v "$qemu_cmd" >/dev/null 2>&1; then
  echo "[smoke-test] QEMU executable not found: $qemu_cmd" >&2
  exit 2
fi

mkdir -p "$log_dir"
: > "$serial_log"
{
  echo "Profile: SeaBIOS, pc, TCG, qemu64, $memory_size RAM, IDE raw disk"
  "$qemu_cmd" --version | head -n 1
  echo "Command: $qemu_cmd -machine pc -accel tcg -cpu qemu64 -drive if=ide,media=disk,format=raw,file=$img_path -boot c -m $memory_size -display none -monitor none -serial file:$serial_log -no-reboot"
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
  -cpu qemu64 \
  -drive "if=ide,media=disk,format=raw,file=$img_path" \
  -boot c -m "$memory_size" \
  -display none -monitor none \
  -serial "file:$serial_log" \
  -no-reboot >> "$qemu_log" 2>&1 &
qemu_pid=$!

deadline=$((SECONDS + timeout_seconds))
while (( SECONDS < deadline )); do
  if grep -Fq '[shell] ready' "$serial_log"; then
    echo "[smoke-test] PASS: shell-ready marker observed."
    echo "[smoke-test] QEMU profile and serial log: $qemu_log, $serial_log"
    exit 0
  fi
  if grep -Eiq 'panic|triple fault|fatal exception' "$serial_log" "$qemu_log"; then
    echo "[smoke-test] FAIL: panic or fatal exception detected." >&2
    break
  fi
  process_state="$(ps -o stat= -p "$qemu_pid" 2>/dev/null || true)"
  if [[ -z "$process_state" || "$process_state" == Z* ]]; then
    wait "$qemu_pid" || true
    echo "[smoke-test] FAIL: QEMU exited before the shell-ready marker." >&2
    break
  fi
  sleep 0.1
done

if grep -Fq '[shell] ready' "$serial_log"; then
  echo "[smoke-test] PASS: shell-ready marker observed."
  echo "[smoke-test] QEMU profile and serial log: $qemu_log, $serial_log"
  exit 0
fi

if (( SECONDS >= deadline )); then
  echo "[smoke-test] FAIL: timed out after ${timeout_seconds}s waiting for shell-ready marker." >&2
fi
echo "---- serial log: $serial_log ----" >&2
tail -n 100 "$serial_log" >&2 || true
echo "---- QEMU log: $qemu_log ----" >&2
tail -n 100 "$qemu_log" >&2 || true
exit 1
