#!/usr/bin/env bash
# F1 concurrency and error-path test.
#
# Boots the CONCURRENCY_TEST image on q35 with a deterministic AHCI fixture and
# xHCI (hub + report-protocol HID keyboard + USB mass storage) plus e1000 user
# networking. Separate kernel tasks drive storage transport reads, block-cache
# reads, USB mass-storage reads, UDP echo polling and ICMP pings while the shell
# polls the USB HID keyboard and the progress watchdog stays armed. The host
# injects `help` twice and sends a UDP echo payload, then requires all worker
# iterations to succeed, no NIC error/counter drift, no watchdog stall and both
# fixtures to remain byte-for-byte unchanged.
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
build_dir="${BUILD_DIR:-build/concurrency-test}"
if [[ "$build_dir" != /* ]]; then build_dir="$repo_root/$build_dir"; fi
img_path="${OS_IMG:-$build_dir/os.img}"
if [[ "$img_path" != /* ]]; then img_path="$repo_root/$img_path"; fi
fixture_dir="$build_dir/fixture"
log_dir="$build_dir/log"
qemu_cmd="${QEMU:-qemu-system-x86_64}"
timeout_seconds="${CONCURRENCY_TEST_TIMEOUT_SECONDS:-120}"
memory_size="${SMOKE_MEMORY:-128M}"
fixture_size_mb="${CONCURRENCY_FIXTURE_MB:-4}"
monitor_port_override="${CONCURRENCY_TEST_MONITOR_PORT:-}"
udp_port_override="${CONCURRENCY_TEST_UDP_PORT:-}"

if [[ ! "$timeout_seconds" =~ ^[1-9][0-9]*$ ]]; then
  echo "[concurrency-test] Invalid CONCURRENCY_TEST_TIMEOUT_SECONDS: $timeout_seconds" >&2
  exit 2
fi
if [[ ! "$fixture_size_mb" =~ ^[1-9][0-9]*$ ]]; then
  echo "[concurrency-test] Invalid CONCURRENCY_FIXTURE_MB: $fixture_size_mb" >&2
  exit 2
fi
if [[ -n "$monitor_port_override" && ! "$monitor_port_override" =~ ^[1-9][0-9]*$ ]]; then
  echo "[concurrency-test] Invalid CONCURRENCY_TEST_MONITOR_PORT: $monitor_port_override" >&2
  exit 2
fi
if [[ -n "$udp_port_override" && ! "$udp_port_override" =~ ^[1-9][0-9]*$ ]]; then
  echo "[concurrency-test] Invalid CONCURRENCY_TEST_UDP_PORT: $udp_port_override" >&2
  exit 2
fi
if [[ ! -f "$img_path" ]]; then
  echo "[concurrency-test] OS image not found: $img_path" >&2
  exit 2
fi
if [[ ! -x "$qemu_cmd" ]] && ! command -v "$qemu_cmd" >/dev/null 2>&1; then
  echo "[concurrency-test] QEMU executable not found: $qemu_cmd" >&2
  exit 2
fi

mkdir -p "$fixture_dir" "$log_dir"
storage_fixture="$fixture_dir/storage-fixture.img"
usb_fixture="$fixture_dir/usb-fixture.img"
serial_log="$log_dir/concurrency-q35.log"
qemu_log="$log_dir/qemu-concurrency-q35.log"
monitor_port="${monitor_port_override:-$((21500 + ($$ % 18000)))}"
udp_port="${udp_port_override:-$((monitor_port + 1))}"
qemu_pid=""
monitor_fd_open=0

python3 "$repo_root/scripts/python/create-storage-fixture.py" \
  --output "$storage_fixture" --size-mb "$fixture_size_mb"
python3 "$repo_root/scripts/python/create-storage-fixture.py" \
  --output "$usb_fixture" --size-mb "$fixture_size_mb"
storage_sha_before="$(sha256sum "$storage_fixture" | awk '{print $1}')"
usb_sha_before="$(sha256sum "$usb_fixture" | awk '{print $1}')"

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
    for _ in $(seq 1 20); do
      kill -0 "$qemu_pid" 2>/dev/null || break
      sleep 0.1
    done
    if kill -0 "$qemu_pid" 2>/dev/null; then
      kill -9 "$qemu_pid" 2>/dev/null || true
    fi
    wait "$qemu_pid" 2>/dev/null || true
  fi
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

fatal_seen() {
  grep -Eiq 'panic|triple fault|fatal exception|===EXC_START===' \
    "$serial_log" "$qemu_log" 2>/dev/null
}

fail_marker_seen() {
  grep -Eq '\[concurrency-test\] FAIL|\[watchdog\] stall detected: no progress' \
    "$serial_log" 2>/dev/null
}

wait_marker() {
  local marker="$1"
  local seconds="$2"
  local deadline=$((SECONDS + seconds))
  while (( SECONDS < deadline )); do
    if grep -qF -- "$marker" "$serial_log" 2>/dev/null; then
      return 0
    fi
    if fatal_seen; then
      echo "[concurrency-test] FAIL: panic or fatal exception detected" >&2
      tail -n 100 "$serial_log" >&2 || true
      return 1
    fi
    if fail_marker_seen; then
      echo "[concurrency-test] FAIL: failure marker observed" >&2
      grep -E '\[concurrency-test\] FAIL|\[watchdog\]' "$serial_log" | tail -n 30 >&2 || true
      return 1
    fi
    if [[ -n "$qemu_pid" ]] && ! kill -0 "$qemu_pid" 2>/dev/null; then
      echo "[concurrency-test] FAIL: QEMU exited before '$marker'" >&2
      tail -n 100 "$serial_log" >&2 || true
      return 1
    fi
    sleep 0.2
  done
  echo "[concurrency-test] FAIL: timed out waiting for '$marker'" >&2
  tail -n 100 "$serial_log" >&2 || true
  return 1
}

wait_marker_count() {
  local marker="$1"
  local want="$2"
  local seconds="$3"
  local deadline=$((SECONDS + seconds))
  while (( SECONDS < deadline )); do
    local count
    count="$(grep -cF -- "$marker" "$serial_log" 2>/dev/null || true)"
    if [[ "$count" -ge "$want" ]]; then
      return 0
    fi
    if fatal_seen || fail_marker_seen; then
      echo "[concurrency-test] FAIL: failure observed while waiting for '$marker' x$want" >&2
      tail -n 100 "$serial_log" >&2 || true
      return 1
    fi
    if [[ -n "$qemu_pid" ]] && ! kill -0 "$qemu_pid" 2>/dev/null; then
      echo "[concurrency-test] FAIL: QEMU exited before '$marker' x$want" >&2
      tail -n 100 "$serial_log" >&2 || true
      return 1
    fi
    sleep 0.2
  done
  echo "[concurrency-test] FAIL: timed out waiting for '$marker' x$want" >&2
  tail -n 100 "$serial_log" >&2 || true
  return 1
}

require_marker() {
  local marker="$1"
  if ! grep -qF -- "$marker" "$serial_log" 2>/dev/null; then
    echo "[concurrency-test] FAIL: missing marker '$marker'" >&2
    tail -n 100 "$serial_log" >&2 || true
    return 1
  fi
}

require_absent() {
  local pattern="$1" description="$2"
  if grep -Eiq -- "$pattern" "$serial_log" 2>/dev/null; then
    echo "[concurrency-test] FAIL: $description" >&2
    grep -Ein -- "$pattern" "$serial_log" | tail -n 20 >&2 || true
    return 1
  fi
}

open_monitor() {
  local attempt
  for attempt in $(seq 1 200); do
    if { exec 3<>"/dev/tcp/127.0.0.1/$monitor_port"; } 2>/dev/null; then
      monitor_fd_open=1
      return 0
    fi
    sleep 0.05
  done
  return 1
}

sendkey() {
  printf 'sendkey %s\n' "$1" >&3
  sleep 0.2
}

inject_help() {
  local key
  for key in h e l p ret; do
    sendkey "$key"
  done
}

udp_echo() {
  local nonce="$1"
  python3 - "$udp_port" "$nonce" <<'PY'
import socket, sys
port, nonce = int(sys.argv[1]), sys.argv[2].encode()
with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
    sock.settimeout(1.0)
    for _ in range(8):
        sock.sendto(nonce, ("127.0.0.1", port))
        try:
            data, _ = sock.recvfrom(2048)
        except socket.timeout:
            continue
        if data == nonce:
            print("echo-ok")
            sys.exit(0)
        sys.exit("unexpected UDP payload: %r" % (data,))
sys.exit("no UDP echo reply")
PY
}

echo "[concurrency-test] Booting q35 with AHCI fixture, xHCI USB and e1000"
: > "$serial_log"
{
  echo "Profile: SeaBIOS, q35, TCG, qemu64, $memory_size RAM"
  echo "Fixtures: storage=$storage_fixture usb=$usb_fixture"
  echo "Monitor tcp/$monitor_port UDP hostfwd $udp_port"
  "$qemu_cmd" --version | head -n 1
} > "$qemu_log"

"$qemu_cmd" \
  -machine q35 \
  -accel tcg \
  -cpu qemu64 \
  -nodefaults \
  -vga std \
  -drive "if=ide,index=0,media=disk,format=raw,file=$img_path" \
  -drive "if=ide,index=1,media=disk,format=raw,file=$storage_fixture,cache=directsync" \
  -blockdev "driver=file,filename=$usb_fixture,node-name=usbfix-file" \
  -blockdev "driver=raw,file=usbfix-file,node-name=usbfix" \
  -device qemu-xhci,id=xhci,p2=4,p3=4 \
  -device usb-hub,id=hub0,bus=xhci.0,port=1 \
  -device usb-kbd,id=kbd0,bus=xhci.0,port=1.1 \
  -device usb-storage,id=usbdisk0,drive=usbfix,bus=xhci.0,port=2 \
  -netdev "user,id=net0,ipv4=on,ipv6=on,hostfwd=udp:127.0.0.1:$udp_port-:7" \
  -device e1000,netdev=net0 \
  -boot c \
  -m "$memory_size" \
  -display none \
  -monitor "tcp:127.0.0.1:$monitor_port,server,nowait" \
  -serial "file:$serial_log" \
  -no-reboot >>"$qemu_log" 2>&1 &
qemu_pid=$!

wait_marker '[concurrency-test] ready' "$timeout_seconds"
wait_marker '[shell] ready' 20

if ! open_monitor; then
  echo "[concurrency-test] FAIL: could not connect to QEMU monitor" >&2
  tail -n 80 "$serial_log" >&2 || true
  exit 1
fi

inject_help
wait_marker_count 'Commands:' 1 20
echo "[concurrency-test] first help delivered over USB HID"

sleep 1.5
inject_help
wait_marker_count 'Commands:' 2 20
echo "[concurrency-test] second help delivered over USB HID"

nonce="novat-concurrency-$$"
result="$(udp_echo "$nonce")"
if [[ "$result" != "echo-ok" ]]; then
  echo "[concurrency-test] FAIL: UDP echo failed: $result" >&2
  tail -n 100 "$serial_log" >&2 || true
  exit 1
fi
echo "[concurrency-test] host UDP echo verified"

wait_marker '[concurrency-test] PASS' 60

require_marker '[concurrency-test] suite start'
require_marker '[concurrency-test] storage device='
require_marker '[concurrency-test] usb device='
require_marker '[concurrency-test] ready'
require_marker '[concurrency-test] storage PASS'
require_marker '[concurrency-test] cache PASS'
require_marker '[concurrency-test] usb PASS'
require_marker '[concurrency-test] network echo PASS'
require_marker '[concurrency-test] network ping PASS'
require_marker '[concurrency-test] counters PASS'
require_marker '[concurrency-test] watchdog PASS'
require_marker '[concurrency-test] PASS'
require_marker '[watchdog] armed'
require_marker '[usbhid] key usage=0b'
require_marker '[usbhid] key usage=08'
require_marker '[usbhid] key usage=0f'
require_marker '[usbhid] key usage=13'
require_absent '\[concurrency-test\] FAIL' "kernel self-test failure marker"
require_absent '\[watchdog\] stall detected: no progress' "watchdog progress stall"
require_absent '\[kbd\] scancode=' "PS/2 keyboard marker in a USB-only profile"

if ! grep -Eq '\[concurrency-test\] iter storage=[1-9][0-9]* cache=[1-9][0-9]* usb=[1-9][0-9]* ping=[1-9][0-9]*' "$serial_log"; then
  echo "[concurrency-test] FAIL: worker iteration summary missing or zero" >&2
  grep -F '[concurrency-test] iter' "$serial_log" >&2 || true
  exit 1
fi
if ! grep -Eq '\[concurrency-test\] counters PASS rx=[0-9]+ tx=[0-9]+' "$serial_log"; then
  echo "[concurrency-test] FAIL: counter check summary missing" >&2
  exit 1
fi
if ! grep -Fq '[concurrency-test] watchdog PASS' "$serial_log"; then
  echo "[concurrency-test] FAIL: watchdog check missing" >&2
  exit 1
fi

if [[ "$(sha256sum "$storage_fixture" | awk '{print $1}')" != "$storage_sha_before" ]]; then
  echo "[concurrency-test] FAIL: AHCI fixture was modified" >&2
  exit 1
fi
if [[ "$(sha256sum "$usb_fixture" | awk '{print $1}')" != "$usb_sha_before" ]]; then
  echo "[concurrency-test] FAIL: USB fixture was modified" >&2
  exit 1
fi
echo "[concurrency-test] fixtures unchanged (sha256)"

close_monitor
kill "$qemu_pid" 2>/dev/null || true
wait "$qemu_pid" 2>/dev/null || true
qemu_pid=""

grep -F '[concurrency-test] iter' "$serial_log" | tail -n 1
grep -F '[concurrency-test] counters PASS' "$serial_log" | tail -n 1
echo "[concurrency-test] PASS: concurrent storage, cache, USB, network and keyboard stress clean"
