#!/usr/bin/env bash
# P5/G13: guest clock and wall-clock behavior on the supported QEMU profiles.
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
build_dir="${BUILD_DIR:-build/vm-time-test}"
[[ "$build_dir" == /* ]] || build_dir="$repo_root/$build_dir"
guest_img="${GUEST_IMG:-$build_dir/guest/os.img}"
no_rtc_img="${NO_RTC_IMG:-$build_dir/no-rtc/os.img}"
[[ "$guest_img" == /* ]] || guest_img="$repo_root/$guest_img"
[[ "$no_rtc_img" == /* ]] || no_rtc_img="$repo_root/$no_rtc_img"
qemu="${QEMU:-qemu-system-x86_64}"
memory="${SMOKE_MEMORY:-128M}"
timeout_seconds="${VM_TIME_TIMEOUT_SECONDS:-90}"
log_dir="$build_dir/log"
mkdir -p "$log_dir"

if [[ ! -f "$guest_img" ]]; then
  echo "[vm-time] missing guest image: $guest_img" >&2
  exit 2
fi
if [[ ! -f "$no_rtc_img" ]]; then
  echo "[vm-time] missing no-RTC image: $no_rtc_img" >&2
  exit 2
fi

qemu_pid=""
cleanup() {
  if [[ -n "$qemu_pid" ]] && kill -0 "$qemu_pid" 2>/dev/null; then
    kill "$qemu_pid" 2>/dev/null || true
    wait "$qemu_pid" 2>/dev/null || true
  fi
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

process_alive() {
  local state
  state="$(ps -o stat= -p "$1" 2>/dev/null || true)"
  [[ -n "$state" && "$state" != Z* ]]
}

wait_marker() {
  local log="$1" marker="$2" deadline=$((SECONDS + timeout_seconds))
  while (( SECONDS < deadline )); do
    grep -Fq "$marker" "$log" 2>/dev/null && return 0
    if [[ -n "$qemu_pid" ]] && ! process_alive "$qemu_pid"; then
      echo "[vm-time] QEMU exited while waiting for '$marker'" >&2
      tail -n 60 "$log" >&2 || true
      return 1
    fi
    sleep 0.1
  done
  echo "[vm-time] timed out waiting for '$marker'" >&2
  tail -n 60 "$log" >&2 || true
  return 1
}

monitor_send() {
  local port="$1" command="$2"
  python3 - "$port" "$command" <<'PY'
import socket, sys, time
port, command = int(sys.argv[1]), sys.argv[2]
with socket.create_connection(("127.0.0.1", port), timeout=3) as sock:
    sock.settimeout(0.2)
    try:
        sock.recv(4096)
    except OSError:
        pass
    sock.sendall((command + "\n").encode())
    time.sleep(0.08)
PY
}

send_text() {
  local port="$1" text="$2" char key
  for ((i=0; i<${#text}; i++)); do
    char="${text:i:1}"
    case "$char" in
      [a-z0-9]) key="$char" ;;
      ' ') key=spc ;;
      '/') key=slash ;;
      *) echo "[vm-time] unsupported injected character: $char" >&2; return 2 ;;
    esac
    monitor_send "$port" "sendkey $key"
    sleep 0.06
  done
  monitor_send "$port" "sendkey ret"
}

start_vm() {
  local machine="$1" image="$2" name="$3" port="$4"
  serial_log="$log_dir/$name-serial.log"
  qemu_log="$log_dir/$name-qemu.log"
  : > "$serial_log"
  "$qemu" -machine "$machine" -accel tcg -cpu qemu64 -m "$memory" \
    -drive "if=ide,media=disk,format=raw,file=$image" -boot c \
    -device isa-debug-exit,iobase=0xf4,iosize=0x04 \
    -display none -monitor "tcp:127.0.0.1:$port,server=on,wait=off" \
    -serial "file:$serial_log" >"$qemu_log" 2>&1 &
  qemu_pid=$!
}

stop_vm() {
  if process_alive "$qemu_pid"; then
    kill "$qemu_pid" 2>/dev/null || true
  fi
  wait "$qemu_pid" 2>/dev/null || true
  qemu_pid=""
}

for machine in pc q35; do
  port=4481
  [[ "$machine" == q35 ]] && port=4482
  echo "[vm-time] $machine: boot, clock self-test, user clock check"
  start_vm "$machine" "$guest_img" "$machine" "$port"

  wait_marker "$serial_log" '[time] wall clock '
  wait_marker "$serial_log" '[vm-time-test] monotonic PASS'
  wait_marker "$serial_log" '[vm-time-test] rtc PASS'
  wait_marker "$serial_log" '[vm-time-test] realtime PASS'
  wait_marker "$serial_log" '[vm-time-test] PASS'
  wait_marker "$serial_log" '[shell] ready'

  # The shell's `exec` replaces the shell task, so run `date` first and end the
  # boot with the user-mode clock check.
  send_text "$port" date
  wait_marker "$serial_log" 'Date: 20'
  wait_marker "$serial_log" 'UTC'

  send_text "$port" 'exec /bin/timecheck'
  wait_marker "$serial_log" '[timecheck] realtime PASS'
  wait_marker "$serial_log" '[timecheck] monotonic PASS'
  wait_marker "$serial_log" '[timecheck] PASS'
  stop_vm

  echo "[vm-time] PASS: $machine monotonic and wall clock"
done

echo "[vm-time] no-RTC profile: invalid wall clock must not block boot"
start_vm pc "$no_rtc_img" no-rtc 4483
wait_marker "$serial_log" '[time] RTC unavailable (fault injection)'
wait_marker "$serial_log" '[vm-time-test] monotonic PASS'
wait_marker "$serial_log" '[vm-time-test] rtc SKIP'
wait_marker "$serial_log" '[vm-time-test] PASS'
wait_marker "$serial_log" '[shell] ready'

if grep -Fq '[vm-time-test] realtime PASS' "$serial_log"; then
  echo "[vm-time] wall clock advanced without an RTC" >&2
  exit 1
fi
if grep -Fq '[time] wall clock ' "$serial_log"; then
  echo "[vm-time] invalid RTC was reported as a valid wall clock" >&2
  exit 1
fi

send_text 4483 date
wait_marker "$serial_log" 'Date: unavailable'

send_text 4483 'exec /bin/timecheck'
wait_marker "$serial_log" '[timecheck] realtime SKIP (no RTC)'
wait_marker "$serial_log" '[timecheck] monotonic PASS'
wait_marker "$serial_log" '[timecheck] PASS'
stop_vm

echo "[vm-time] PASS: monotonic time, wall clock, user interface, invalid-RTC fallback"
