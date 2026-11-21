#!/usr/bin/env bash
# K1 scheduler release test.
#
# Boots the SCHEDULER_TEST image on SeaBIOS pc. The kernel runs its picker and
# sleep-deadline self-test before starting tasks, then the embedded ring-3
# stest program measures nanosleep, checks duration bounds, and verifies that
# equal-priority writers interleave. The script holds the VM open briefly to
# catch a delayed panic.
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
build_dir="${BUILD_DIR:-build/scheduler}"
if [[ "$build_dir" != /* ]]; then build_dir="$repo_root/$build_dir"; fi
img_path="${OS_IMG:-$build_dir/os.img}"
if [[ "$img_path" != /* ]]; then img_path="$repo_root/$img_path"; fi
log_dir="$build_dir/log"
serial_log="$log_dir/serial.log"
qemu_log="$log_dir/qemu-scheduler.log"
qemu_cmd="${QEMU:-qemu-system-x86_64}"
timeout_seconds="${SCHEDULER_TEST_TIMEOUT_SECONDS:-120}"
stress_seconds="${SCHEDULER_STRESS_SECONDS:-3}"
memory_size="${SMOKE_MEMORY:-128M}"
cpu_model="${SCHEDULER_TEST_CPU:-qemu64}"
qemu_pid=""

if [[ ! "$timeout_seconds" =~ ^[1-9][0-9]*$ ]]; then
  echo "[scheduler-test] Invalid SCHEDULER_TEST_TIMEOUT_SECONDS: $timeout_seconds" >&2
  exit 2
fi
if [[ ! "$stress_seconds" =~ ^[0-9]+$ ]]; then
  echo "[scheduler-test] Invalid SCHEDULER_STRESS_SECONDS: $stress_seconds" >&2
  exit 2
fi
if [[ ! -f "$img_path" ]]; then
  echo "[scheduler-test] OS image not found: $img_path" >&2
  exit 2
fi
if [[ ! -x "$qemu_cmd" ]] && ! command -v "$qemu_cmd" >/dev/null 2>&1; then
  echo "[scheduler-test] QEMU executable not found: $qemu_cmd" >&2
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
  '[schedtest] scheduler self-test start'
  '[schedtest] round-robin head PASSED'
  '[schedtest] round-robin a->b PASSED'
  '[schedtest] round-robin b->c PASSED'
  '[schedtest] round-robin wrap c->a PASSED'
  '[schedtest] priority beats round-robin PASSED'
  '[schedtest] sleep holds before deadline PASSED'
  '[schedtest] sleep wakes at deadline PASSED'
  '[schedtest] blocked task skipped PASSED'
  '[schedtest] scheduler self-test PASSED'
  '[stest] user scheduler suite start'
  '[stest] nanosleep deadline PASSED'
  '[stest] nanosleep bounds PASSED'
  '[stest] timer-preemptive fairness PASSED'
  '[stest] All scheduler tests PASSED'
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

check_interleave() {
  local seq counts max_run=1 run=1 prev="" c i
  seq="$(grep -ao '<[ABC]>' "$serial_log" | tr -d '<>\n')"
  if [[ ${#seq} -ne 30 ]]; then
    echo "[scheduler-test] FAIL: expected 30 interleave tokens, got ${#seq}." >&2
    return 1
  fi
  local count_a=0 count_b=0 count_c=0
  for ((i = 0; i < ${#seq}; i++)); do
    c="${seq:i:1}"
    case "$c" in
      A) count_a=$((count_a + 1)) ;;
      B) count_b=$((count_b + 1)) ;;
      C) count_c=$((count_c + 1)) ;;
    esac
    if [[ "$c" == "$prev" ]]; then
      run=$((run + 1))
    else
      run=1
    fi
    prev="$c"
    (( run > max_run )) && max_run=$run
  done
  if [[ $count_a -ne 10 || $count_b -ne 10 || $count_c -ne 10 ]]; then
    echo "[scheduler-test] FAIL: token counts A=$count_a B=$count_b C=$count_c (expected 10 each)." >&2
    return 1
  fi
  if (( max_run > 3 )); then
    echo "[scheduler-test] FAIL: fairness run length $max_run (children did not interleave)." >&2
    echo "[scheduler-test] Sequence: $seq" >&2
    return 1
  fi
  echo "[scheduler-test] interleave sequence: $seq"
  return 0
}

pass_if_stable() {
  check_interleave || exit 1
  sleep "$stress_seconds"
  if grep -Eiq 'panic|triple fault|fatal exception|===EXC_START===' "$serial_log" "$qemu_log"; then
    echo "[scheduler-test] FAIL: panic or fatal exception during stress window." >&2
    exit 1
  fi
  process_state="$(ps -o stat= -p "$qemu_pid" 2>/dev/null || true)"
  if [[ -z "$process_state" || "$process_state" == Z* ]]; then
    echo "[scheduler-test] FAIL: QEMU exited during the stress window." >&2
    exit 1
  fi

  echo "[scheduler-test] PASS: scheduler markers observed and the VM stayed alive."
  for s in "${seen_markers[@]}"; do
    echo "    - $s"
  done
  echo "[scheduler-test] QEMU profile and serial log: $qemu_log, $serial_log"
  exit 0
}

deadline=$((SECONDS + timeout_seconds))
while (( SECONDS < deadline )); do
  for m in "${required_markers[@]}"; do
    check_marker "$m" || true
  done

  if grep -Eiq 'panic|triple fault|fatal exception|===EXC_START===' "$serial_log" "$qemu_log"; then
    echo "[scheduler-test] FAIL: panic or fatal exception detected." >&2
    tail -n 80 "$serial_log" >&2 || true
    break
  fi
  if grep -Eq '\[(memtest|stest|schedtest)\].* FAILED\r?$' "$serial_log"; then
    echo "[scheduler-test] FAIL: test failure marker observed." >&2
    grep -E '\[(memtest|stest|schedtest)\].* FAILED\r?$' "$serial_log" >&2 || true
    exit 1
  fi

  if all_seen; then
    pass_if_stable
  fi

  process_state="$(ps -o stat= -p "$qemu_pid" 2>/dev/null || true)"
  if [[ -z "$process_state" || "$process_state" == Z* ]]; then
    wait "$qemu_pid" || true
    echo "[scheduler-test] FAIL: QEMU exited before all markers observed." >&2
    break
  fi
  sleep 0.1
done

echo "[scheduler-test] FAIL: timed out after ${timeout_seconds}s." >&2
tail -n 80 "$serial_log" >&2 || true
exit 1
