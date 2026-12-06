#!/usr/bin/env bash
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
build_dir="${BUILD_DIR:-build/measured-boot-test}"
if [[ "$build_dir" != /* ]]; then build_dir="$repo_root/$build_dir"; fi
img_path="${OS_IMG:-$build_dir/os-uefi.img}"
if [[ "$img_path" != /* ]]; then img_path="$repo_root/$img_path"; fi
log_dir="$build_dir/log"
qemu_cmd="${QEMU:-qemu-system-x86_64}"
swtpm_cmd="${SWTPM:-swtpm}"
ovmf="${OVMF:-/usr/share/qemu/OVMF.fd}"
timeout_seconds="${MEASURED_BOOT_TIMEOUT_SECONDS:-60}"
memory_size="${SMOKE_MEMORY:-128M}"
qemu_pid=""
swtpm_pid=""
runtime_dir=""
pcr8_result=""

for command_name in "$qemu_cmd" "$swtpm_cmd" python3; do
  if ! command -v "$command_name" >/dev/null 2>&1; then
    echo "[measured-boot-test] Required command not found: $command_name" >&2
    exit 2
  fi
done
if [[ ! -f "$img_path" || ! -r "$ovmf" ]]; then
  echo "[measured-boot-test] Missing UEFI image or OVMF firmware" >&2
  echo "  image: $img_path" >&2
  echo "  OVMF:  $ovmf" >&2
  exit 2
fi
if [[ ! "$timeout_seconds" =~ ^[1-9][0-9]*$ ]]; then
  echo "[measured-boot-test] Invalid MEASURED_BOOT_TIMEOUT_SECONDS: $timeout_seconds" >&2
  exit 2
fi

mkdir -p "$log_dir"
cleanup() {
  if [[ -n "$qemu_pid" ]] && kill -0 "$qemu_pid" 2>/dev/null; then
    kill "$qemu_pid" 2>/dev/null || true
    wait "$qemu_pid" 2>/dev/null || true
  fi
  if [[ -n "$swtpm_pid" ]] && kill -0 "$swtpm_pid" 2>/dev/null; then
    kill "$swtpm_pid" 2>/dev/null || true
    wait "$swtpm_pid" 2>/dev/null || true
  fi
  if [[ -n "$runtime_dir" && -d "$runtime_dir" ]]; then
    rm -rf -- "$runtime_dir"
  fi
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

require_marker() {
  local log="$1" marker="$2"
  if ! grep -qF -- "$marker" "$log"; then
    echo "[measured-boot-test] FAIL: missing '$marker' in $log" >&2
    tail -n 100 "$log" >&2 || true
    return 1
  fi
}

wait_for_marker() {
  local marker="$1" log="$2" seconds="$3"
  local deadline=$((SECONDS + seconds))
  while (( SECONDS < deadline )); do
    if grep -qF -- "$marker" "$log" 2>/dev/null; then return 0; fi
    if grep -Eiq 'panic|triple fault|fatal exception' "$log" 2>/dev/null; then
      echo "[measured-boot-test] FAIL: fatal boot condition" >&2
      tail -n 100 "$log" >&2 || true
      return 1
    fi
    if [[ -n "$qemu_pid" ]] && ! kill -0 "$qemu_pid" 2>/dev/null; then
      echo "[measured-boot-test] FAIL: QEMU exited while waiting for '$marker'" >&2
      tail -n 100 "$log" >&2 || true
      return 1
    fi
    sleep 0.25
  done
  echo "[measured-boot-test] FAIL: timed out waiting for '$marker'" >&2
  tail -n 100 "$log" >&2 || true
  return 1
}

stop_processes() {
  if [[ -n "$qemu_pid" ]] && kill -0 "$qemu_pid" 2>/dev/null; then
    kill "$qemu_pid" 2>/dev/null || true
    wait "$qemu_pid" 2>/dev/null || true
  fi
  qemu_pid=""
  if [[ -n "$swtpm_pid" ]] && kill -0 "$swtpm_pid" 2>/dev/null; then
    kill "$swtpm_pid" 2>/dev/null || true
    wait "$swtpm_pid" 2>/dev/null || true
  fi
  swtpm_pid=""
}

send_cat_command() {
  local port="$1"
  python3 - "$port" <<'PY'
import socket
import sys
import time

port = int(sys.argv[1])
deadline = time.monotonic() + 10
while True:
    try:
        monitor = socket.create_connection(("127.0.0.1", port), timeout=1)
        break
    except OSError:
        if time.monotonic() >= deadline:
            raise
        time.sleep(0.1)

keys = [
    "c", "a", "t", "spc", "slash", "s", "y", "s", "slash",
    "k", "e", "r", "n", "e", "l", "slash", "m", "e", "a",
    "s", "u", "r", "e", "d", "minus", "b", "o", "o", "t",
    "slash", "l", "o", "g", "ret",
]
for key in keys:
    monitor.sendall(("sendkey " + key + "\n").encode())
    time.sleep(0.12)
monitor.close()
PY
}

run_boot() {
  local run_id="$1" exercise_cat="$2"
  local serial_log="$log_dir/measured-boot-$run_id.log"
  local qemu_log="$log_dir/qemu-measured-boot-$run_id.log"
  local control_socket monitor_port
  : > "$serial_log"
  runtime_dir="$(mktemp -d "${TMPDIR:-/tmp}/novatos-measured-boot.XXXXXX")"
  control_socket="$runtime_dir/control.sock"
  mkdir -p "$runtime_dir/state"

  "$swtpm_cmd" socket --tpm2 --tpmstate "dir=$runtime_dir/state" \
    --ctrl "type=unixio,path=$control_socket" \
    >"$qemu_log.swtpm" 2>&1 &
  swtpm_pid=$!
  local socket_deadline=$((SECONDS + 10))
  while (( SECONDS < socket_deadline )) && [[ ! -S "$control_socket" ]]; do
    if ! kill -0 "$swtpm_pid" 2>/dev/null; then
      echo "[measured-boot-test] FAIL: swtpm exited during startup" >&2
      cat "$qemu_log.swtpm" >&2 || true
      return 1
    fi
    sleep 0.1
  done
  if [[ ! -S "$control_socket" ]]; then
    echo "[measured-boot-test] FAIL: swtpm did not create its control socket" >&2
    cat "$qemu_log.swtpm" >&2 || true
    return 1
  fi
  monitor_port="$(python3 -c 'import socket; s=socket.socket(); s.bind(("127.0.0.1",0)); print(s.getsockname()[1]); s.close()')"

  {
    echo "Profile: OVMF, q35, TCG, TPM-CRB, $memory_size RAM"
    "$qemu_cmd" --version | head -n 1
  } > "$qemu_log"
  "$qemu_cmd" \
    -machine q35,accel=tcg \
    -cpu qemu64 \
    -m "$memory_size" \
    -bios "$ovmf" \
    -drive if=none,id=uefi,format=raw,file="$img_path" \
    -device qemu-xhci,id=xhci \
    -device usb-storage,drive=uefi,bootindex=1 \
    -chardev "socket,id=chrtpm,path=$control_socket" \
    -tpmdev "emulator,id=tpm0,chardev=chrtpm" \
    -device tpm-crb,tpmdev=tpm0 \
    -display none \
    -serial "file:$serial_log" \
    -monitor "tcp:127.0.0.1:$monitor_port,server=on,wait=off" \
    -no-reboot \
    >>"$qemu_log" 2>&1 &
  qemu_pid=$!

  wait_for_marker "[shell] ready" "$serial_log" "$timeout_seconds"
  require_marker "$serial_log" "[tpm] ready interface=CRB"
  require_marker "$serial_log" "[measured-boot] kernel image extended into PCR 8"
  require_marker "$serial_log" "event=NovaT UEFI loader: kernel image"
  require_marker "$serial_log" "event=NovaT kernel: kernel handoff"
  require_marker "$serial_log" "[measured-boot] event log ready"
  require_marker "$serial_log" "PCR 8 sha256="

  local firmware_line first_event_line loader_line kernel_line
  firmware_line="$(grep -nF 'TCG2 firmware event log' "$serial_log" | head -n 1 | cut -d: -f1)"
  first_event_line="$(grep -nE '^PCR [0-9]+ type=' "$serial_log" | head -n 1 | cut -d: -f1)"
  loader_line="$(grep -nF 'event=NovaT UEFI loader: kernel image' "$serial_log" | head -n 1 | cut -d: -f1)"
  kernel_line="$(grep -nF 'PCR 8 kernel extension' "$serial_log" | head -n 1 | cut -d: -f1)"
  if [[ -z "$firmware_line" || -z "$first_event_line" || -z "$loader_line" ||
        -z "$kernel_line" ]] ||
     (( firmware_line >= first_event_line || first_event_line >= loader_line ||
        loader_line >= kernel_line )); then
    echo "[measured-boot-test] FAIL: firmware/loader/kernel event order is invalid" >&2
    tail -n 100 "$serial_log" >&2 || true
    return 1
  fi

  if [[ "$exercise_cat" == "yes" ]]; then
    send_cat_command "$monitor_port"
    local deadline=$((SECONDS + 20))
    while (( SECONDS < deadline )); do
      if [[ "$(grep -Fc '[measured-boot] event log ready' "$serial_log" || true)" -ge 2 ]]; then
        break
      fi
      sleep 0.25
    done
    if [[ "$(grep -Fc '[measured-boot] event log ready' "$serial_log" || true)" -lt 2 ]]; then
      echo "[measured-boot-test] FAIL: shell cat did not reproduce the sysfs log" >&2
      tail -n 100 "$serial_log" >&2 || true
      return 1
    fi
  fi

  local pcr8
  pcr8="$(grep -Eo 'PCR 8 sha256=[0-9a-f]{64}' "$serial_log" | head -n 1 | sed 's/^PCR 8 sha256=//')"
  if [[ ! "$pcr8" =~ ^[0-9a-f]{64}$ ]]; then
    echo "[measured-boot-test] FAIL: no valid PCR 8 readback in $serial_log" >&2
    return 1
  fi
  stop_processes
  rm -rf -- "$runtime_dir"
  runtime_dir=""
  pcr8_result="$pcr8"
}

echo "[measured-boot-test] Booting with a fresh swtpm state and checking the sysfs dump"
run_boot first yes
pcr8_first="$pcr8_result"
echo "[measured-boot-test] Rebooting with fresh swtpm state to compare PCR 8"
run_boot second no
pcr8_second="$pcr8_result"
if [[ "$pcr8_first" != "$pcr8_second" ]]; then
  echo "[measured-boot-test] FAIL: PCR 8 differs across fresh boots" >&2
  echo "  first:  $pcr8_first" >&2
  echo "  second: $pcr8_second" >&2
  exit 1
fi
echo "[measured-boot-test] PASS: firmware/loader/kernel event order, PCR 8 reproducibility, and shell log dump"
