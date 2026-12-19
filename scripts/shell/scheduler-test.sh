#!/usr/bin/env bash
# K1/F1 scheduler release test.
#
# Boots the SCHEDULER_TEST image on SeaBIOS `pc` (PIT timer) and `q35` (LAPIC
# timer). The kernel runs its deterministic picker/sleep-deadline/sync
# self-test before tasks start, then the embedded ring-3 stest program measures
# nanosleep and equal-priority fairness. A post-scheduler kernel task drives
# mutex and semaphore contention, sleep/wakeup ordering, priority selection
# under load, storage reads, a watchdog diagnostic, and a soak window while
# the host injects `help` through the QEMU monitor. The gate requires the soak
# to complete with storage reads succeeding and no lost focus on either timer
# profile, and holds the VM open briefly to catch a delayed panic.
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
build_dir="${BUILD_DIR:-build/scheduler}"
if [[ "$build_dir" != /* ]]; then build_dir="$repo_root/$build_dir"; fi
img_path="${OS_IMG:-$build_dir/os.img}"
if [[ "$img_path" != /* ]]; then img_path="$repo_root/$img_path"; fi
log_dir="$build_dir/log"
qemu_cmd="${QEMU:-qemu-system-x86_64}"
timeout_seconds="${SCHEDULER_TEST_TIMEOUT_SECONDS:-240}"
stress_seconds="${SCHEDULER_STRESS_SECONDS:-60}"
memory_size="${SMOKE_MEMORY:-128M}"
cpu_model="${SCHEDULER_TEST_CPU:-qemu64}"
monitor_base_port="${SCHEDULER_TARGET_MONITOR_PORT:-}"
qemu_pid=""
monitor_fd_open=0
profile_index=0

if [[ ! "$timeout_seconds" =~ ^[1-9][0-9]*$ ]]; then
  echo "[scheduler-test] Invalid SCHEDULER_TEST_TIMEOUT_SECONDS: $timeout_seconds" >&2
  exit 2
fi
if [[ ! "$stress_seconds" =~ ^[1-9][0-9]*$ || "$stress_seconds" -gt 180 ]]; then
  echo "[scheduler-test] Invalid SCHEDULER_STRESS_SECONDS: $stress_seconds" >&2
  exit 2
fi
if [[ -n "$monitor_base_port" && ! "$monitor_base_port" =~ ^[1-9][0-9]*$ ]]; then
  echo "[scheduler-test] Invalid SCHEDULER_TARGET_MONITOR_PORT: $monitor_base_port" >&2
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

close_monitor() {
  if [[ "$monitor_fd_open" == 1 ]]; then
    { exec 3>&-; } 2>/dev/null || true
    { exec 3<&-; } 2>/dev/null || true
    monitor_fd_open=0
  fi
}

cleanup() {
  close_monitor
  if [[ -n "$qemu_pid" ]] && kill -0 "$qemu_pid" 2>/dev/null; then
    kill "$qemu_pid" 2>/dev/null || true
    wait "$qemu_pid" 2>/dev/null || true
  fi
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

fatal_seen() {
  local log="$1"
  grep -Eiq 'panic|triple fault|fatal exception|===EXC_START===' "$log" 2>/dev/null
}

failure_seen() {
  local log="$1"
  grep -Eq '\[(schedtest|stest|schedstress)\].* FAILED\r?$' "$log" 2>/dev/null ||
    grep -Eq '\[schedstress\] suite FAILED\r?$' "$log" 2>/dev/null
}

wait_for_marker() {
  local log="$1" marker="$2" seconds="$3"
  local deadline=$((SECONDS + seconds))
  while (( SECONDS < deadline )); do
    if grep -Fq -- "$marker" "$log" 2>/dev/null; then
      return 0
    fi
    if ! kill -0 "$qemu_pid" 2>/dev/null; then
      return 1
    fi
    sleep 0.2
  done
  return 1
}

open_monitor() {
  local port="$1" attempt
  for attempt in $(seq 1 200); do
    if { exec 3<>"/dev/tcp/127.0.0.1/$port"; } 2>/dev/null; then
      monitor_fd_open=1
      return 0
    fi
    sleep 0.05
  done
  return 1
}

sendkey() {
  printf 'sendkey %s\n' "$1" >&3
  sleep 0.15
}

inject_help() {
  local key
  for key in h e l p ret; do
    sendkey "$key"
  done
}

require_marker() {
  local log="$1" marker="$2"
  if ! grep -Fq -- "$marker" "$log" 2>/dev/null; then
    echo "[scheduler-test] FAIL: missing marker '$marker' in $log" >&2
    echo "--- last 100 lines ---" >&2
    tail -n 100 "$log" >&2 || true
    return 1
  fi
}

check_interleave() {
  local log="$1"
  local seq counts max_run=1 run=1 prev="" c i
  seq="$(grep -ao '<[ABC]>' "$log" 2>/dev/null | tr -d '<>\n' || true)"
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

run_profile() {
  local machine="$1" expected_source="$2" expected_apic="$3"
  local serial_log="$log_dir/scheduler-$machine.log"
  local qemu_log="$log_dir/qemu-scheduler-$machine.log"
  local monitor_port
  if [[ -n "$monitor_base_port" ]]; then
    monitor_port=$((monitor_base_port + profile_index))
  else
    monitor_port=$((22000 + ($$ + profile_index * 41) % 18000))
  fi
  profile_index=$((profile_index + 1))

  echo "[scheduler-test] Booting $machine profile (timer $expected_source)"
  : > "$serial_log"
  {
    echo "Profile: SeaBIOS, $machine, TCG, $cpu_model, $memory_size RAM, monitor tcp/$monitor_port"
    "$qemu_cmd" --version | head -n 1
  } > "$qemu_log"

  "$qemu_cmd" \
    -machine "$machine" \
    -accel tcg \
    -cpu "$cpu_model" \
    -drive "if=ide,media=disk,format=raw,file=$img_path" \
    -boot c -m "$memory_size" \
    -display none \
    -monitor "tcp:127.0.0.1:$monitor_port,server,nowait" \
    -serial "file:$serial_log" \
    -no-reboot >> "$qemu_log" 2>&1 &
  qemu_pid=$!

  local deadline=$((SECONDS + timeout_seconds))
  local soak_started=0
  local shell_ready=0
  local last_inject=-100
  local injected_help=0

  while (( SECONDS < deadline )); do
    if fatal_seen "$serial_log"; then
      echo "[scheduler-test] FAIL: panic or fatal exception detected ($machine)." >&2
      tail -n 100 "$serial_log" >&2 || true
      return 1
    fi
    if failure_seen "$serial_log"; then
      echo "[scheduler-test] FAIL: test failure marker observed ($machine)." >&2
      grep -E '\[(schedtest|stest|schedstress)\].* FAILED' "$serial_log" >&2 || true
      return 1
    fi
    if grep -Fq '[watchdog] stall detected: no progress' "$serial_log" 2>/dev/null; then
      echo "[scheduler-test] FAIL: watchdog reported a progress stall ($machine)." >&2
      grep -F '[watchdog]' "$serial_log" | tail -n 20 >&2 || true
      return 1
    fi

    if [[ $shell_ready -eq 0 ]] && grep -Fq '[shell] ready' "$serial_log" 2>/dev/null; then
      shell_ready=1
      if ! open_monitor "$monitor_port"; then
        echo "[scheduler-test] FAIL: could not connect to QEMU monitor on port $monitor_port" >&2
        return 1
      fi
    fi
    if [[ $soak_started -eq 0 ]] && grep -Fq '[schedstress] soak start' "$serial_log" 2>/dev/null; then
      soak_started=1
      last_inject=-100
    fi

    # Keep keyboard input active during the whole soak window.
    if [[ $shell_ready -eq 1 && $soak_started -eq 1 ]] &&
       (( SECONDS - last_inject >= 5 )); then
      inject_help
      last_inject=$SECONDS
      injected_help=$((injected_help + 1))
    fi

    if grep -Fq '[schedstress] All scheduler stress tests PASSED' "$serial_log" 2>/dev/null; then
      break
    fi

    if ! kill -0 "$qemu_pid" 2>/dev/null; then
      echo "[scheduler-test] FAIL: QEMU exited before all markers ($machine)." >&2
      tail -n 100 "$serial_log" >&2 || true
      return 1
    fi
    sleep 0.2
  done

  if ! grep -Fq '[schedstress] All scheduler stress tests PASSED' "$serial_log" 2>/dev/null; then
    echo "[scheduler-test] FAIL: timed out waiting for the stress suite ($machine)." >&2
    tail -n 100 "$serial_log" >&2 || true
    return 1
  fi

  local required_markers=(
    "[schedtest] scheduler self-test start"
    "[schedtest] round-robin head PASSED"
    "[schedtest] round-robin a->b PASSED"
    "[schedtest] round-robin b->c PASSED"
    "[schedtest] round-robin wrap c->a PASSED"
    "[schedtest] priority beats round-robin PASSED"
    "[schedtest] sleep holds before deadline PASSED"
    "[schedtest] sleep wakes at deadline PASSED"
    "[schedtest] blocked task skipped PASSED"
    "[schedtest] deadline order first PASSED"
    "[schedtest] deadline order second PASSED"
    "[schedtest] deadline order third PASSED"
    "[schedtest] priority pick highest PASSED"
    "[schedtest] priority pick next PASSED"
    "[schedtest] priority pick wraps PASSED"
    "[schedtest] semaphore try_wait counts down PASSED"
    "[schedtest] semaphore wait consumes PASSED"
    "[schedtest] mutex try_lock rejects second owner PASSED"
    "[schedtest] mutex unlock clears owner PASSED"
    "[schedtest] scheduler self-test PASSED"
    "[stest] user scheduler suite start"
    "[stest] nanosleep deadline PASSED"
    "[stest] nanosleep bounds PASSED"
    "[stest] timer-preemptive fairness PASSED"
    "[stest] All scheduler tests PASSED"
    "[schedstress] suite start"
    "[schedstress] mutex contention PASSED"
    "[schedstress] semaphore contention PASSED"
    "[schedstress] sleep wake order PASSED"
    "[schedstress] priority under load PASSED"
    "[schedstress] storage reads PASSED"
    "[schedstress] watchdog diagnostic PASSED"
    "[watchdog] stall detected: forced-selftest"
    "[schedstress] soak start"
    "[schedstress] soak PASSED"
    "[schedstress] All scheduler stress tests PASSED"
    "[shell] ready"
    "[timer] source=$expected_source rate=100 Hz"
  )
  if [[ "$expected_apic" == 1 ]]; then
    required_markers+=(
      "[apic] local APIC enabled"
      "[apic] timer initialized at 100 Hz"
    )
  fi
  local marker
  for marker in "${required_markers[@]}"; do
    require_marker "$serial_log" "$marker" || return 1
  done

  check_interleave "$serial_log" || return 1

  if ! grep -Eq '\[schedstress\] soak ticks=[0-9]+ reads=[1-9][0-9]* failed_reads=0' "$serial_log"; then
    echo "[scheduler-test] FAIL: missing successful soak storage summary ($machine)." >&2
    grep -F '[schedstress] soak' "$serial_log" >&2 || true
    return 1
  fi
  local soak_ticks
  soak_ticks="$(grep -o '\[schedstress\] soak ticks=[0-9]*' "$serial_log" |
    tail -n 1 | sed 's/.*=//')"
  if (( soak_ticks < stress_seconds * 100 )); then
    echo "[scheduler-test] FAIL: soak lasted ${soak_ticks} ticks, expected at least $((stress_seconds * 100))." >&2
    return 1
  fi

  if ! grep -Fq '[kbd] scancode=23' "$serial_log"; then
    echo "[scheduler-test] FAIL: injected keyboard input did not reach the kernel ($machine)." >&2
    return 1
  fi
  if ! grep -Fq 'Commands:' "$serial_log"; then
    echo "[scheduler-test] FAIL: shell did not answer injected help during stress ($machine)." >&2
    return 1
  fi
  if (( injected_help < 1 )); then
    echo "[scheduler-test] FAIL: no keyboard injection occurred ($machine)." >&2
    return 1
  fi
  echo "[scheduler-test] $machine: injected help $injected_help time(s), soak ticks=$soak_ticks"

  close_monitor
  if [[ -n "$qemu_pid" ]] && kill -0 "$qemu_pid" 2>/dev/null; then
    kill "$qemu_pid" 2>/dev/null || true
    wait "$qemu_pid" 2>/dev/null || true
  fi
  qemu_pid=""

  echo "[scheduler-test] PASS: $machine markers observed and the stress suite completed."
  echo "[scheduler-test] QEMU profile and serial log: $qemu_log, $serial_log"
}

run_profile pc PIT 0
run_profile q35 LAPIC 1
echo "[scheduler-test] PASS: scheduler/sync gate green on pc and q35."
