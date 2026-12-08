#!/usr/bin/env bash
# U1 bootstrap gate: load and run a no-libc ET_DYN/PIE containing RELATIVE RELA.
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
build_dir="${BUILD_DIR:-build/u1-test}"
[[ "$build_dir" == /* ]] || build_dir="$repo_root/$build_dir"
image="${OS_IMG:-$build_dir/os.img}"
[[ "$image" == /* ]] || image="$repo_root/$image"
qemu="${QEMU:-qemu-system-x86_64}"
memory="${SMOKE_MEMORY:-128M}"
log_dir="$build_dir/log"
serial_log="$log_dir/serial.log"
qemu_log="$log_dir/qemu.log"
mkdir -p "$log_dir"
[[ -f "$image" ]] || { echo "[u1-test] missing image: $image" >&2; exit 2; }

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

: > "$serial_log"
"$qemu" -machine pc -accel tcg -cpu qemu64 -m "$memory" \
  -drive "if=ide,media=disk,format=raw,file=$image" -boot c \
  -display none -monitor tcp:127.0.0.1:4477,server=on,wait=off \
  -serial "file:$serial_log" >"$qemu_log" 2>&1 &
qemu_pid=$!

wait_marker() {
  local marker="$1" deadline=$((SECONDS + 90))
  while (( SECONDS < deadline )); do
    grep -Fq "$marker" "$serial_log" 2>/dev/null && return 0
    if ! kill -0 "$qemu_pid" 2>/dev/null; then
      echo "[u1-test] QEMU exited waiting for $marker" >&2
      tail -n 60 "$serial_log" >&2 || true
      exit 1
    fi
    sleep 0.1
  done
  echo "[u1-test] timed out waiting for $marker" >&2
  tail -n 80 "$serial_log" >&2 || true
  exit 1
}

monitor_key() {
  python3 - "$1" <<'PY'
import socket, sys, time
with socket.create_connection(("127.0.0.1", 4477), timeout=3) as s:
    s.settimeout(.1)
    try: s.recv(4096)
    except OSError: pass
    s.sendall(("sendkey " + sys.argv[1] + "\n").encode())
    time.sleep(.06)
PY
}
send_command() {
  local text="$1" c key
  for ((i=0; i<${#text}; i++)); do
    c="${text:i:1}"
    case "$c" in
      [a-z0-9]) key="$c" ;;
      '/') key=slash ;;
      ' ') key=spc ;;
      *) echo "[u1-test] unsupported key: $c" >&2; exit 2 ;;
    esac
    monitor_key "$key"
  done
  monitor_key ret
}

wait_marker '[shell] ready'
send_command 'exec /bin/dynhello'
wait_marker '[U1] dynamic PIE relocation PASS'
echo "[u1-test] PASS: ET_DYN relative relocation executed"
