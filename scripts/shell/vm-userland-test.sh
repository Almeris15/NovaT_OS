#!/usr/bin/env bash
# U2/G16: userland editor/copy and persistent cold-boot verification.
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
build_dir="${BUILD_DIR:-build/vm-userland}"
[[ "$build_dir" == /* ]] || build_dir="$repo_root/$build_dir"
os_img="${OS_IMG:-$build_dir/os.img}"
[[ "$os_img" == /* ]] || os_img="$repo_root/$os_img"
qemu="${QEMU:-qemu-system-x86_64}"
memory="${SMOKE_MEMORY:-128M}"
disk="$build_dir/persist.img"
log_dir="$build_dir/log"
serial_log="$log_dir/serial.log"
qemu_log="$log_dir/qemu.log"
monitor_port=4479
qemu_pid=""
mkdir -p "$log_dir"
[[ -f "$os_img" ]] || { echo "[vm-userland] missing OS image: $os_img" >&2; exit 2; }

cleanup() {
  if [[ -n "$qemu_pid" ]] && kill -0 "$qemu_pid" 2>/dev/null; then
    kill "$qemu_pid" 2>/dev/null || true
    wait "$qemu_pid" 2>/dev/null || true
  fi
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

python3 "$repo_root/scripts/python/create-btrfs-fixture.py" \
  --output "$disk" --variant mutable --size-mb 128 --label NOVATU2ROOT

start_vm() {
  : > "$serial_log"
  "$qemu" -machine q35 -accel tcg -cpu qemu64 -m "$memory" \
    -drive "if=ide,index=0,media=disk,format=raw,file=$os_img" \
    -drive "if=ide,index=1,media=disk,format=raw,file=$disk" -boot c \
    -display none -monitor "tcp:127.0.0.1:$monitor_port,server=on,wait=off" \
    -serial "file:$serial_log" >"$qemu_log" 2>&1 &
  qemu_pid=$!
}
wait_for() {
  local marker="$1" deadline=$((SECONDS + 90))
  while (( SECONDS < deadline )); do
    grep -Fq "$marker" "$serial_log" 2>/dev/null && return 0
    if ! kill -0 "$qemu_pid" 2>/dev/null; then
      echo "[vm-userland] QEMU exited waiting for $marker" >&2
      tail -n 80 "$serial_log" >&2 || true
      exit 1
    fi
    sleep 0.1
  done
  echo "[vm-userland] timeout waiting for $marker" >&2
  tail -n 80 "$serial_log" >&2 || true
  exit 1
}
stop_vm() {
  if [[ -n "$qemu_pid" ]] && kill -0 "$qemu_pid" 2>/dev/null; then
    kill "$qemu_pid" 2>/dev/null || true
    wait "$qemu_pid" 2>/dev/null || true
  fi
  qemu_pid=""
}
send_key() {
  python3 - "$monitor_port" "$1" <<'PY'
import socket, sys, time
with socket.create_connection(("127.0.0.1", int(sys.argv[1])), timeout=3) as sock:
    sock.settimeout(.1)
    try: sock.recv(4096)
    except OSError: pass
    sock.sendall(("sendkey " + sys.argv[2] + "\n").encode())
    time.sleep(.07)
PY
}
send_text() {
  local text="$1" ch key
  for ((i=0; i<${#text}; i++)); do
    ch="${text:i:1}"
    case "$ch" in
      [a-z0-9]) key="$ch" ;;
      '/') key=slash ;;
      '.') key=dot ;;
      '-') key=minus ;;
      ' ') key=spc ;;
      *) echo "[vm-userland] unsupported injected character: $ch" >&2; exit 2 ;;
    esac
    send_key "$key"
  done
  send_key ret
}

echo "[vm-userland] Boot 1: edit and save a persistent text file"
start_vm
wait_for '[shell] ready'
send_text 'exec /bin/editor'
wait_for 'NovaT Editor v1.0'
send_text 'n u2 editor persisted'
send_text 's /persist/u2.txt'
send_text q
wait_for 'Saved 1 lines to /persist/u2.txt'

stop_vm

echo "[vm-userland] Boot 2: copy the cold-booted editor file"
start_vm
wait_for '[shell] ready'
send_text 'exec /bin/fileutil copy /persist/u2.txt /persist/u2-copy.txt'
wait_for 'Copied '
stop_vm

python3 "$repo_root/scripts/python/create-btrfs-fixture.py" \
  --verify-text "$disk" --text-name u2-copy.txt \
  --expected-text $'u2 editor persisted\n'
echo "[vm-userland] PASS: editor save, fileutil copy, and cold-boot persistence"
