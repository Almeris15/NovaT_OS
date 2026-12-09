#!/usr/bin/env bash
# G11: QEMU guest reboot/shutdown plus optional-device absence coverage.
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
build_dir="${BUILD_DIR:-build/vm-lifecycle}"
[[ "$build_dir" == /* ]] || build_dir="$repo_root/$build_dir"
img_path="${OS_IMG:-$build_dir/os.img}"
[[ "$img_path" == /* ]] || img_path="$repo_root/$img_path"
qemu="${QEMU:-qemu-system-x86_64}"
memory="${SMOKE_MEMORY:-128M}"
timeout_seconds="${VM_LIFECYCLE_TIMEOUT_SECONDS:-60}"
log_dir="$build_dir/log"
mkdir -p "$log_dir"

if [[ ! -f "$img_path" ]]; then
  echo "[vm-lifecycle] missing BIOS image: $img_path" >&2
  exit 2
fi
if ! command -v "$qemu" >/dev/null 2>&1 && [[ ! -x "$qemu" ]]; then
  echo "[vm-lifecycle] QEMU executable not found: $qemu" >&2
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
      *) echo "[vm-lifecycle] unsupported injected character: $char" >&2; return 2 ;;
    esac
    monitor_send "$port" "sendkey $key"
    sleep 0.06
  done
  monitor_send "$port" "sendkey ret"
}

wait_marker() {
  local log="$1" marker="$2" deadline=$((SECONDS + timeout_seconds))
  while (( SECONDS < deadline )); do
    grep -Fq "$marker" "$log" 2>/dev/null && return 0
    if [[ -n "$qemu_pid" ]] && ! kill -0 "$qemu_pid" 2>/dev/null; then
      echo "[vm-lifecycle] QEMU exited while waiting for $marker" >&2
      tail -n 50 "$log" >&2 || true
      return 1
    fi
    sleep 0.1
  done
  echo "[vm-lifecycle] timed out waiting for $marker" >&2
  tail -n 50 "$log" >&2 || true
  return 1
}

process_alive() {
  local state
  state="$(ps -o stat= -p "$1" 2>/dev/null || true)"
  [[ -n "$state" && "$state" != Z* ]]
}

for machine in pc q35; do
  port=4461
  [[ "$machine" == q35 ]] && port=4462
  serial_log="$log_dir/$machine-serial.log"
  qemu_log="$log_dir/$machine-qemu.log"
  : > "$serial_log"
  "$qemu" -machine "$machine" -accel tcg -cpu qemu64 -m "$memory" \
    -drive "if=ide,media=disk,format=raw,file=$img_path" -boot c \
    -device isa-debug-exit,iobase=0xf4,iosize=0x04 \
    -display none -monitor "tcp:127.0.0.1:$port,server=on,wait=off" \
    -serial "file:$serial_log" >"$qemu_log" 2>&1 &
  qemu_pid=$!
  wait_marker "$serial_log" '[shell] ready'

  send_text "$port" reboot
  wait_marker "$serial_log" '[lifecycle] guest reboot requested'
  deadline=$((SECONDS + timeout_seconds))
  while (( SECONDS < deadline )); do
    boots="$(grep -Fc '[shell] ready' "$serial_log" 2>/dev/null || true)"
    if (( boots >= 2 )); then break; fi
    if ! process_alive "$qemu_pid"; then
      echo "[vm-lifecycle] $machine QEMU terminated instead of resetting" >&2
      exit 1
    fi
    sleep 0.1
  done
  (( boots >= 2 )) || { echo "[vm-lifecycle] $machine reboot did not reach shell again" >&2; exit 1; }

  send_text "$port" shutdown
  wait_marker "$serial_log" '[lifecycle] guest shutdown requested'
  deadline=$((SECONDS + 10))
  while (( SECONDS < deadline )) && process_alive "$qemu_pid"; do sleep 0.1; done
  if process_alive "$qemu_pid"; then
    echo "[vm-lifecycle] $machine guest shutdown did not terminate QEMU" >&2
    exit 1
  fi
  wait "$qemu_pid" 2>/dev/null || true
  qemu_pid=""
  echo "[vm-lifecycle] PASS: $machine guest reboot and shutdown"
done

# Framebuffer absence is a direct QEMU profile. The kernel must retain its
# legacy text/serial console and still reach the shell.
serial_log="$log_dir/no-framebuffer-serial.log"
qemu_log="$log_dir/no-framebuffer-qemu.log"
: > "$serial_log"
"$qemu" -machine pc -accel tcg -cpu qemu64 -m "$memory" \
  -drive "if=ide,media=disk,format=raw,file=$img_path" -boot c -vga none \
  -device isa-debug-exit,iobase=0xf4,iosize=0x04 \
  -display none -monitor none -serial "file:$serial_log" \
  >"$qemu_log" 2>&1 &
qemu_pid=$!
wait_marker "$serial_log" '[shell] ready'
grep -Fq '[boot] framebuffer=unavailable' "$serial_log" || {
  echo "[vm-lifecycle] framebuffer absence did not report legacy fallback" >&2
  exit 1
}
cleanup
qemu_pid=""
echo "[vm-lifecycle] PASS: no-framebuffer fallback reached shell"

# Reuse the established optional-storage gate.
make_cmd="${MAKE:-make}"
if ! "$make_cmd" -C "$repo_root" STORAGE_BUILD_DIR="$build_dir/storage-absent" \
    OS_IMG="$build_dir/storage-absent/os.img" \
    QEMU="$qemu" SMOKE_MEMORY="$memory" storage-absent-test; then
  exit 1
fi
# A no-TPM boot is independent of swtpm availability. TIS/CRB command testing
# remains covered by make tpm-test.
serial_log="$log_dir/no-tpm-serial.log"
qemu_log="$log_dir/no-tpm-qemu.log"
: > "$serial_log"
"$qemu" -machine q35 -accel tcg -cpu qemu64 -m "$memory" \
  -drive "if=ide,media=disk,format=raw,file=$img_path" -boot c \
  -display none -monitor none -serial "file:$serial_log" \
  >"$qemu_log" 2>&1 &
qemu_pid=$!
wait_marker "$serial_log" '[shell] ready'
grep -Fq '[tpm] disabled (no ACPI TPM2 device)' "$serial_log" || {
  echo "[vm-lifecycle] missing graceful no-TPM diagnostic" >&2
  exit 1
}
cleanup
qemu_pid=""
echo "[vm-lifecycle] PASS: no-TPM boot reached shell"

echo "[vm-lifecycle] PASS: guest lifecycle and optional-device absence matrix"
