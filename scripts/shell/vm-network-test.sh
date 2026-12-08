#!/usr/bin/env bash
# G14: VM networking (e1000 + ARP/IPv4/IPv6/ICMP/UDP) on QEMU profiles.
#
# Each profile boots with QEMU user-mode networking, requires the guest
# self-test (NIC, link, loopback, ARP/NDP, ICMP/ICMPv6), sends host UDP echo
# traffic over IPv4 and IPv6 hostfwd, then exercises shell commands. A no-NIC
# boot must still reach the shell.
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
build_dir="${BUILD_DIR:-build/vm-network-test}"
[[ "$build_dir" == /* ]] || build_dir="$repo_root/$build_dir"
image="${OS_IMG:-$build_dir/os.img}"
[[ "$image" == /* ]] || image="$repo_root/$image"
no_test_image="${NO_TEST_IMG:-$build_dir/no-test/os.img}"
[[ "$no_test_image" == /* ]] || no_test_image="$repo_root/$no_test_image"
qemu="${QEMU:-qemu-system-x86_64}"
memory="${SMOKE_MEMORY:-128M}"
timeout_seconds="${VM_NETWORK_TIMEOUT_SECONDS:-90}"
log_dir="$build_dir/log"
mkdir -p "$log_dir"

if [[ ! -f "$image" ]]; then
  echo "[vm-network] missing image: $image" >&2
  exit 2
fi
if [[ ! -f "$no_test_image" ]]; then
  echo "[vm-network] missing no-test image: $no_test_image" >&2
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
      echo "[vm-network] QEMU exited while waiting for '$marker'" >&2
      tail -n 80 "$log" >&2 || true
      return 1
    fi
    sleep 0.1
  done
  echo "[vm-network] timed out waiting for '$marker'" >&2
  tail -n 80 "$log" >&2 || true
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
      '.') key=dot ;;
      '-') key=minus ;;
      ':') key=shift+semicolon ;;
      *) echo "[vm-network] unsupported injected character: $char" >&2; return 2 ;;
    esac
    monitor_send "$port" "sendkey $key"
    sleep 0.06
  done
  monitor_send "$port" "sendkey ret"
}

udp_echo() {
  local port="$1" nonce="$2"
  python3 - "$port" "$nonce" <<'PY'
import socket, sys
port, nonce = int(sys.argv[1]), sys.argv[2].encode()
with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
    sock.settimeout(5)
    for _ in range(6):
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

start_vm() {
  local machine="$1" name="$2" monitor_port="$3" udp_port="$4"
  local vm_image="$image"
  [[ -n "$udp_port" ]] || vm_image="$no_test_image"
  serial_log="$log_dir/$name-serial.log"
  qemu_log="$log_dir/$name-qemu.log"
  : > "$serial_log"
  if [[ -n "$udp_port" ]]; then
    "$qemu" -machine "$machine" -accel tcg -cpu qemu64 -m "$memory" \
      -drive "if=ide,media=disk,format=raw,file=$vm_image" -boot c \
      -netdev "user,id=net0,ipv4=on,ipv6=on,hostfwd=udp:127.0.0.1:$udp_port-:7" \
      -device e1000,netdev=net0 \
      -display none -monitor "tcp:127.0.0.1:$monitor_port,server=on,wait=off" \
      -serial "file:$serial_log" >"$qemu_log" 2>&1 &
  else
    "$qemu" -machine "$machine" -accel tcg -cpu qemu64 -m "$memory" \
      -drive "if=ide,media=disk,format=raw,file=$vm_image" -boot c \
      -nic none \
      -display none -monitor "tcp:127.0.0.1:$monitor_port,server=on,wait=off" \
      -serial "file:$serial_log" >"$qemu_log" 2>&1 &
  fi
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
  monitor_port=4491
  udp_port=4492
  [[ "$machine" == q35 ]] && monitor_port=4493 && udp_port=4494
  echo "[vm-network] $machine: boot, ARP/ICMP, host UDP echo"

  start_vm "$machine" "$machine" "$monitor_port" "$udp_port"

  wait_marker "$serial_log" '[net] e1000 '
  wait_marker "$serial_log" '[net] static config ip=10.0.2.15'
  wait_marker "$serial_log" '[vm-network-test] nic PASS'
  wait_marker "$serial_log" '[vm-network-test] loopback PASS'
  wait_marker "$serial_log" '[vm-network-test] arp PASS'
  wait_marker "$serial_log" '[vm-network-test] icmp PASS'
  wait_marker "$serial_log" '[vm-network-test] ipv6-config PASS'
  wait_marker "$serial_log" '[vm-network-test] udp echo ready'

  nonce="novat-g14-${machine}-$$"
  result="$(udp_echo "$udp_port" "$nonce")"
  if [[ "$result" != "echo-ok" ]]; then
    echo "[vm-network] UDP echo failed on $machine: $result" >&2
    tail -n 80 "$serial_log" >&2 || true
    exit 1
  fi
  echo "[vm-network] $machine: UDP echo verified"

  wait_marker "$serial_log" '[vm-network-test] udp PASS'
  wait_marker "$serial_log" '[vm-network-test] PASS'
  wait_marker "$serial_log" '[shell] ready'

  send_text "$monitor_port" ifconfig
  wait_marker "$serial_log" 'net0: link up'
  wait_marker "$serial_log" 'inet 10.0.2.15 netmask 255.255.255.0 gateway 10.0.2.2'
  wait_marker "$serial_log" 'inet6 fec0:0:0:0:0:0:0:15/64 gateway fec0:0:0:0:0:0:0:2'

  stop_vm

  echo "[vm-network] PASS: $machine ARP/ICMP, IPv6 config, UDP and shell diagnostics"
done

echo "[vm-network] no-NIC profile: network absence must not block boot"
image="$no_test_image"
start_vm pc no-nic 4495 ""
wait_marker "$serial_log" '[net] no supported NIC (network disabled)'
wait_marker "$serial_log" '[init] subsystem net: optional failed'
wait_marker "$serial_log" '[shell] ready'

send_text 4495 ifconfig
wait_marker "$serial_log" 'net0: no supported NIC'
stop_vm

echo "[vm-network] PASS: e1000 IPv4/IPv6 config, ARP/ICMP, UDP, optional absence"
