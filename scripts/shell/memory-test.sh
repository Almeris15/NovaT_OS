#!/usr/bin/env bash
# K0 memory-hardening fault-injection test.
#
# Boots the MEMORY_TEST image on SeaBIOS pc with SMEP exposed. The kernel runs
# its allocator and heap-failure self-tests, then the embedded ring-3 mtest
# program exercises invalid user faults, NX/W^X policy, duplicate release,
# controlled OOM, CoW OOM, and post-OOM frame reclamation. After the suite
# finishes, the harness injects `help` through the PS/2 keyboard and requires
# the shell to answer, proving the kernel and shell survived the OOM kills.
#
# Two memory profiles run against the same image: 64 MiB (default gate) and
# 32 MiB (tighter, above the 24 MiB boot-contract minimum).
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
build_dir="${BUILD_DIR:-build/memory}"
if [[ "$build_dir" != /* ]]; then build_dir="$repo_root/$build_dir"; fi
img_path="${OS_IMG:-$build_dir/os.img}"
if [[ "$img_path" != /* ]]; then img_path="$repo_root/$img_path"; fi
log_dir="$build_dir/log"
qemu_cmd="${QEMU:-qemu-system-x86_64}"
timeout_seconds="${MEMORY_TEST_TIMEOUT_SECONDS:-120}"
high_memory="${MEMORY_TEST_MEMORY:-64M}"
# Use the `-` form so an explicit empty value disables the second profile.
low_memory="${MEMORY_TEST_LOW_MEMORY-32M}"
cpu_model="${MEMORY_TEST_CPU:-qemu64,+smep}"
qemu_pid=""
profile_index=0
serial_log=""
qemu_log=""

if [[ ! "$timeout_seconds" =~ ^[1-9][0-9]*$ ]]; then
  echo "[memory-test] Invalid MEMORY_TEST_TIMEOUT_SECONDS: $timeout_seconds" >&2
  exit 2
fi
for size in "$high_memory" "$low_memory"; do
  if [[ -z "$size" ]]; then
    continue
  fi
  if [[ ! "$size" =~ ^[1-9][0-9]*[KMG]$ ]]; then
    echo "[memory-test] Invalid memory size: $size" >&2
    exit 2
  fi
done
if [[ ! -f "$img_path" ]]; then
  echo "[memory-test] OS image not found: $img_path" >&2
  exit 2
fi
if [[ ! -x "$qemu_cmd" ]] && ! command -v "$qemu_cmd" >/dev/null 2>&1; then
  echo "[memory-test] QEMU executable not found: $qemu_cmd" >&2
  exit 2
fi
if ! command -v python3 >/dev/null 2>&1; then
  echo "[memory-test] python3 is required for monitor key injection" >&2
  exit 2
fi

mkdir -p "$log_dir"

declare -a required_markers=(
  '[vmm] SMEP enabled'
  '[vmm] user W^X enforced'
  '[memtest] kernel frame double-free rejected'
  '[memtest] kernel reserved-frame free rejected'
  '[memtest] kernel invalid-frame free rejected'
  '[memtest] kernel heap OOM returned NULL'
  '[memtest] kernel heap duplicate free ignored'
  '[memtest] kernel heap reuse PASSED'
  '[memtest] heap accounting/fragmentation PASSED'
  '[memtest] heap canary detection PASSED'
  '[memtest] VMA split/merge/growdown table PASSED'
  '[memtest] page-table exhaustion recoverable PASSED'
  '[memtest] kernel allocator self-test PASSED'
  '[memtest] kernel heap failure-injection start'
  '[memtest] heap fail_after task_create NULL PASSED'
  '[memtest] heap fail_after task stack cleanup PASSED'
  '[memtest] heap fail_after vfs write rejected PASSED'
  '[memtest] heap fail_after vfs open/read safe PASSED'
  '[memtest] heap fail_after pipe creation safe PASSED'
  '[memtest] heap fail_after elf read rejected PASSED'
  '[memtest] heap fail_after exec load rollback PASSED'
  '[memtest] kernel heap failure-injection recovery PASSED'
  '[memtest] kernel heap failure injections PASSED'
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
  '[memtest] post-OOM frame reclamation PASSED'
  '[memtest] CoW OOM SIGBUS PASSED'
  '[memtest] post-OOM frame reclamation after CoW PASSED'
  '[memtest] All memory-hardening tests PASSED'
  '[shell] ready'
)

cleanup() {
  if [[ -n "$qemu_pid" ]] && kill -0 "$qemu_pid" 2>/dev/null; then
    kill "$qemu_pid" 2>/dev/null || true
    wait "$qemu_pid" 2>/dev/null || true
  fi
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

stop_vm() {
  if [[ -n "$qemu_pid" ]] && kill -0 "$qemu_pid" 2>/dev/null; then
    kill "$qemu_pid" 2>/dev/null || true
    wait "$qemu_pid" 2>/dev/null || true
  fi
  qemu_pid=""
}

fail() {
  echo "[memory-test] FAIL: $*" >&2
  if [[ -n "$serial_log" && -f "$serial_log" ]]; then
    tail -n 80 "$serial_log" >&2 || true
  fi
  exit 1
}

all_markers_seen() {
  local log="$1" marker
  for marker in "${required_markers[@]}"; do
    # The serial log grows while QEMU writes it; a concurrent read on a shared
    # filesystem can report a transient error, so ignore read failures here and
    # let the deadline decide the outcome.
    grep -Fq -- "$marker" "$log" 2>/dev/null || return 1
  done
  return 0
}

fatal_seen() {
  grep -Eiq 'panic|triple fault|fatal exception|===EXC_START===' "$@" 2>/dev/null
}

wait_all_markers() {
  local log="$1"
  local deadline=$((SECONDS + timeout_seconds))
  while (( SECONDS < deadline )); do
    if all_markers_seen "$log"; then
      return 0
    fi
    if fatal_seen "$log" "$qemu_log"; then
      return 1
    fi
    if grep -Eq '\[memtest\].* FAILED\r?$' "$log" 2>/dev/null; then
      return 1
    fi
    if ! kill -0 "$qemu_pid" 2>/dev/null; then
      return 1
    fi
    sleep 0.1
  done
  return 1
}

wait_for_marker() {
  local log="$1" marker="$2" seconds="$3"
  local deadline=$((SECONDS + seconds))
  while (( SECONDS < deadline )); do
    grep -Fq -- "$marker" "$log" 2>/dev/null && return 0
    kill -0 "$qemu_pid" 2>/dev/null || return 1
    sleep 0.1
  done
  return 1
}

wait_for_tail_marker() {
  local log="$1" from_line="$2" marker="$3" seconds="$4"
  local deadline=$((SECONDS + seconds))
  while (( SECONDS < deadline )); do
    if tail -n "+$((from_line + 1))" "$log" 2>/dev/null | grep -Fq -- "$marker"; then
      return 0
    fi
    kill -0 "$qemu_pid" 2>/dev/null || return 1
    sleep 0.1
  done
  return 1
}

inject_help() {
  local port="$1"
  python3 - "$port" <<'PY'
import socket, sys, time

port = int(sys.argv[1])
with socket.create_connection(("127.0.0.1", port), timeout=5) as sock:
    sock.settimeout(0.2)
    for key in ("h", "e", "l", "p", "ret"):
        try:
            sock.recv(4096)
        except OSError:
            pass
        sock.sendall(("sendkey %s\n" % key).encode())
        time.sleep(0.15)
PY
}

run_profile() {
  local mem_size="$1" label="$2"
  local monitor_port
  if [[ -n "${MEMORY_TEST_MONITOR_PORT:-}" ]]; then
    monitor_port=$((MEMORY_TEST_MONITOR_PORT + profile_index))
  else
    monitor_port=$((20000 + ($$ + profile_index * 37) % 20000))
  fi
  profile_index=$((profile_index + 1))

  serial_log="$log_dir/serial-$label.log"
  qemu_log="$log_dir/qemu-memory-$label.log"
  : > "$serial_log"
  {
    echo "Profile: SeaBIOS, pc, TCG, $cpu_model, $mem_size RAM, IDE raw disk"
    echo "Monitor: tcp/127.0.0.1/$monitor_port"
    "$qemu_cmd" --version | head -n 1
  } > "$qemu_log"

  echo "[memory-test] Booting $label profile ($mem_size)"
  "$qemu_cmd" \
    -machine pc \
    -accel tcg \
    -cpu "$cpu_model" \
    -drive "if=ide,media=disk,format=raw,file=$img_path" \
    -boot c -m "$mem_size" \
    -display none \
    -monitor "tcp:127.0.0.1:$monitor_port,server=on,wait=off" \
    -serial "file:$serial_log" \
    -no-reboot >> "$qemu_log" 2>&1 &
  qemu_pid=$!

  if ! wait_all_markers "$serial_log"; then
    if fatal_seen "$serial_log" "$qemu_log"; then
      fail "$label profile: panic or fatal exception detected."
    fi
    if grep -Eq '\[memtest\].* FAILED\r?$' "$serial_log"; then
      grep -E '\[memtest\].* FAILED\r?$' "$serial_log" >&2 || true
      fail "$label profile: memory test failure marker observed."
    fi
    fail "$label profile: timed out or QEMU exited before all markers."
  fi

  if ! wait_for_marker "$serial_log" '[shell] ready' 30; then
    fail "$label profile: shell did not reach its ready marker after OOM."
  fi

  # The shell may already be running, so require the command output to appear
  # after the injection point rather than accepting an earlier boot message.
  local before_line
  before_line="$(wc -l < "$serial_log")"
  if ! inject_help "$monitor_port"; then
    fail "$label profile: failed to inject 'help' through the QEMU monitor."
  fi
  if ! wait_for_tail_marker "$serial_log" "$before_line" 'Commands:' 30; then
    fail "$label profile: shell did not answer 'help' after the OOM kills."
  fi

  sleep 0.2
  if fatal_seen "$serial_log" "$qemu_log"; then
    fail "$label profile: panic or fatal exception detected after 'help'."
  fi
  if grep -Eq '\[memtest\].* FAILED\r?$' "$serial_log"; then
    fail "$label profile: failure marker observed after 'help'."
  fi
  if ! kill -0 "$qemu_pid" 2>/dev/null; then
    fail "$label profile: QEMU exited after the shell answered."
  fi

  echo "[memory-test] $label profile PASS ($mem_size)"
  for marker in "${required_markers[@]}"; do
    echo "    - $marker"
  done
  echo "[memory-test] $label logs: $serial_log, $qemu_log"
  stop_vm
}

run_profile "$high_memory" high
if [[ -n "$low_memory" ]]; then
  run_profile "$low_memory" low
fi

echo "[memory-test] PASS: memory-hardening, OOM recovery, and shell-survival markers observed."
