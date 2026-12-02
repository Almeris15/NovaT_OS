#!/usr/bin/env bash
# Interrupt, exception, timer, and keyboard release test.
#
# Boots the same INTERRUPT_TEST image on the SeaBIOS `pc` (PIT timer) and
# `q35` (LAPIC timer) machine types. On each profile it requires:
#   - the boot-time breakpoint and spurious-IRQ self-test to pass,
#   - injected PS/2 scancodes to reach the shell and run `help`,
#   - a switch to the AZERTY layout (and back) driven by injected scancodes,
#   - the tick source marker for the profile,
#   - a timer-stress window with no fatal exception and a plausible tick
#     delta over INTERRUPT_STRESS_SECONDS.
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
build_dir="${BUILD_DIR:-build}"
if [[ "$build_dir" != /* ]]; then build_dir="$repo_root/$build_dir"; fi
img_path="${OS_IMG:-$build_dir/os.img}"
if [[ "$img_path" != /* ]]; then img_path="$repo_root/$img_path"; fi
log_dir="$build_dir/log"
qemu_cmd="${QEMU:-qemu-system-x86_64}"
memory_size="${SMOKE_MEMORY:-128M}"
stress_seconds="${INTERRUPT_STRESS_SECONDS:-60}"
boot_timeout="${INTERRUPT_BOOT_TIMEOUT_SECONDS:-120}"
monitor_base_port="${INTERRUPT_MONITOR_PORT:-}"
qemu_pid=""
monitor_fd_open=0
profile_index=0

if [[ ! "$stress_seconds" =~ ^[1-9][0-9]*$ ]]; then
  echo "[interrupt-test] Invalid INTERRUPT_STRESS_SECONDS: $stress_seconds" >&2
  exit 2
fi
if [[ -n "$monitor_base_port" && ! "$monitor_base_port" =~ ^[1-9][0-9]*$ ]]; then
  echo "[interrupt-test] Invalid INTERRUPT_MONITOR_PORT: $monitor_base_port" >&2
  exit 2
fi
if [[ ! -f "$img_path" ]]; then
  echo "[interrupt-test] OS image not found: $img_path" >&2
  exit 2
fi
if [[ ! -x "$qemu_cmd" ]] && ! command -v "$qemu_cmd" >/dev/null 2>&1; then
  echo "[interrupt-test] QEMU executable not found: $qemu_cmd" >&2
  exit 2
fi

mkdir -p "$log_dir"

close_monitor() {
  if [[ "$monitor_fd_open" == 1 ]]; then
    exec 3>&- 2>/dev/null || true
    exec 3<&- 2>/dev/null || true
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

require_marker() {
  local log="$1" marker="$2"
  if ! grep -qF -- "$marker" "$log"; then
    echo "[interrupt-test] FAIL: missing marker '$marker' in $log" >&2
    echo "--- last 60 lines ---" >&2
    tail -n 60 "$log" >&2 || true
    return 1
  fi
}

require_absent() {
  local log="$1" pattern="$2" description="$3"
  if grep -Eiq -- "$pattern" "$log"; then
    echo "[interrupt-test] FAIL: $description (matched '$pattern')" >&2
    grep -Ein -- "$pattern" "$log" | tail -n 20 >&2 || true
    return 1
  fi
}

last_tick() {
  local log="$1" value
  value="$(grep -o '\[timer\] tick=[0-9]*' "$log" 2>/dev/null | tail -n 1 | sed 's/.*=//' || true)"
  printf '%s' "${value:-0}"
}

open_monitor() {
  local port="$1" attempt
  for attempt in $(seq 1 200); do
    # bash /dev/tcp opens a socket; the monitor is listening by then.
    if exec 3<>"/dev/tcp/127.0.0.1/$port" 2>/dev/null; then
      monitor_fd_open=1
      return 0
    fi
    sleep 0.05
  done
  return 1
}

sendkey() {
  printf 'sendkey %s\n' "$1" >&3
  sleep 0.25
}

wait_marker() {
  local log="$1" marker="$2" timeout="${3:-20}"
  local deadline=$((SECONDS + timeout))
  while (( SECONDS < deadline )); do
    if grep -qF -- "$marker" "$log" 2>/dev/null; then
      return 0
    fi
    if ! kill -0 "$qemu_pid" 2>/dev/null; then
      return 1
    fi
    sleep 0.25
  done
  return 1
}

run_profile() {
  local machine="$1" expected_source="$2" expected_q35="$3"
  local serial_log="$log_dir/interrupt-$machine.log"
  local qemu_log="$log_dir/qemu-interrupt-$machine.log"
  local monitor_port
  if [[ -n "$monitor_base_port" ]]; then
    monitor_port=$((monitor_base_port + profile_index))
  else
    monitor_port=$((20000 + ($$ + profile_index * 37) % 20000))
  fi
  profile_index=$((profile_index + 1))

  echo "[interrupt-test] Booting $machine profile (timer $expected_source)"
  : > "$serial_log"
  {
    echo "Profile: SeaBIOS, $machine, TCG, qemu64, $memory_size RAM, monitor tcp/$monitor_port"
    "$qemu_cmd" --version | head -n 1
  } > "$qemu_log"

  "$qemu_cmd" \
    -machine "$machine" \
    -accel tcg \
    -cpu qemu64 \
    -drive if=ide,media=disk,format=raw,file="$img_path" \
    -boot c \
    -m "$memory_size" \
    -display none \
    -serial "file:$serial_log" \
    -monitor "tcp:127.0.0.1:$monitor_port,server,nowait" \
    -no-reboot >>"$qemu_log" 2>&1 &
  qemu_pid=$!

  local deadline=$((SECONDS + boot_timeout))
  while (( SECONDS < deadline )); do
    if grep -qF "[shell] ready" "$serial_log" 2>/dev/null &&
       grep -qF "[irq-test] PASS" "$serial_log" 2>/dev/null; then
      break
    fi
    if ! kill -0 "$qemu_pid" 2>/dev/null; then
      echo "[interrupt-test] FAIL: QEMU exited before the shell was ready" >&2
      tail -n 80 "$serial_log" >&2 || true
      return 1
    fi
    sleep 0.2
  done

  require_marker "$serial_log" "[shell] ready"
  require_marker "$serial_log" "[irq-test] PASS"
  require_marker "$serial_log" "[irq-test] breakpoint recovered"
  require_marker "$serial_log" "[exc] vector=3 name=Breakpoint"
  require_marker "$serial_log" "[irq-test] spurious IRQ7 and IRQ15 handled"
  require_marker "$serial_log" "[irq] spurious irq=7 count=1"
  require_marker "$serial_log" "[irq] spurious irq=15 count=1"
  require_marker "$serial_log" "[timer] source=$expected_source rate=100 Hz"

  if [[ "$expected_q35" == 1 ]]; then
    require_marker "$serial_log" "[apic] local APIC enabled"
    require_marker "$serial_log" "[apic] timer initialized at 100 Hz"
  fi

  # Wait for the first 10 s heartbeat so the stress delta has a baseline.
  local tick_start=0
  deadline=$((SECONDS + 30))
  while (( SECONDS < deadline )); do
    tick_start="$(last_tick "$serial_log")"
    if (( tick_start > 0 )); then
      break
    fi
    sleep 0.25
  done
  if (( tick_start == 0 )); then
    echo "[interrupt-test] FAIL: no timer heartbeat before keyboard injection" >&2
    tail -n 60 "$serial_log" >&2 || true
    return 1
  fi

  if ! open_monitor "$monitor_port"; then
    echo "[interrupt-test] FAIL: could not connect to QEMU monitor on port $monitor_port" >&2
    return 1
  fi

  # Type "help" and press Return. Scancodes: h=0x23 e=0x12 l=0x26 p=0x19,
  # Return=0x1c. The keyboard driver logs each press on the serial line and
  # the shell executes the command only if the whole path works.
  sendkey h
  sendkey e
  sendkey l
  sendkey p
  sendkey ret

  deadline=$((SECONDS + 20))
  while (( SECONDS < deadline )); do
    if grep -qF "Commands:" "$serial_log" 2>/dev/null; then
      break
    fi
    sleep 0.25
  done

  # Layout switch through the PS/2 path: "keymap fr" is typed with US
  # positions, then bare "keymap" and "keymap us" are typed with AZERTY
  # positions (m sits on the US-semicolon key, a on the US-q key).
  for key in k e y m a p spc f r ret; do sendkey "$key"; done
  if ! wait_marker "$serial_log" "Keyboard layout: fr (AZERTY)" 20; then
    echo "[interrupt-test] FAIL: PS/2 layout switch to fr did not reach the shell" >&2
    tail -n 60 "$serial_log" >&2 || true
    return 1
  fi
  for key in k e y semicolon q p ret; do sendkey "$key"; done
  if ! wait_marker "$serial_log" "Available: us (QWERTY), fr (AZERTY)" 20; then
    echo "[interrupt-test] FAIL: AZERTY positions did not produce 'keymap'" >&2
    tail -n 60 "$serial_log" >&2 || true
    return 1
  fi
  for key in k e y semicolon q p spc u s ret; do sendkey "$key"; done
  if ! wait_marker "$serial_log" "Keyboard layout: us (QWERTY)" 20; then
    echo "[interrupt-test] FAIL: PS/2 layout switch back to us failed" >&2
    tail -n 60 "$serial_log" >&2 || true
    return 1
  fi
  close_monitor

  require_marker "$serial_log" "[kbd] scancode=23 ascii='h'"
  require_marker "$serial_log" "[kbd] scancode=12 ascii='e'"
  require_marker "$serial_log" "[kbd] scancode=26 ascii='l'"
  require_marker "$serial_log" "[kbd] scancode=19 ascii='p'"
  require_marker "$serial_log" "[kbd] scancode=1c"
  require_marker "$serial_log" "Commands:"
  require_marker "$serial_log" "Keyboard layout: fr (AZERTY)"
  require_marker "$serial_log" "Available: us (QWERTY), fr (AZERTY)"

  echo "[interrupt-test] $machine: holding timer stress for ${stress_seconds}s"
  sleep "$stress_seconds"

  local tick_end
  tick_end="$(last_tick "$serial_log")"
  local expected=$((stress_seconds * 100))
  # The kernel logs a heartbeat every 1000 ticks (10 s at 100 Hz), so the
  # last logged value can lag the wall clock by almost one interval. Allow
  # that much slack on top of the 80% floor so short stress windows are not
  # judged on heartbeat phase.
  local minimum=$((expected * 4 / 5 - 1000))
  if (( minimum < 0 )); then minimum=0; fi
  local delta=$((tick_end - tick_start))
  echo "[interrupt-test] $machine: ticks $tick_start -> $tick_end (delta $delta, minimum $minimum)"

  if (( delta < minimum )); then
    echo "[interrupt-test] FAIL: timer advanced only $delta ticks in ${stress_seconds}s" >&2
    tail -n 60 "$serial_log" >&2 || true
    return 1
  fi

  require_absent "$serial_log" '\[exc\] fatal=1' "a fatal exception was logged"
  require_absent "$serial_log" 'panic|triple fault|fatal exception|===EXC_START===' \
    "a panic or fatal exception marker was logged"
  require_absent "$serial_log" '\[irq-test\] FAIL' "the interrupt self-test reported a failure"

  if ! kill -0 "$qemu_pid" 2>/dev/null; then
    echo "[interrupt-test] FAIL: QEMU exited during the $machine stress window" >&2
    tail -n 60 "$serial_log" >&2 || true
    return 1
  fi

  kill "$qemu_pid" 2>/dev/null || true
  wait "$qemu_pid" 2>/dev/null || true
  qemu_pid=""

  echo "[interrupt-test] $machine profile passed"
}

run_profile pc PIT 0
run_profile q35 LAPIC 1

echo "[interrupt-test] PASS: exceptions, spurious IRQs, keyboard, keymap, and timer stress verified on pc and q35"
