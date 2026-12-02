#!/usr/bin/env bash
# K2b xHCI test (phase 3).
#
# Boots the USB_TEST image on q35 with qemu-xhci, a USB 2.0 hub on root port 1,
# a USB HID keyboard behind that hub (port 1.1) and a USB mass-storage fixture
# on root port 2. The machine is started with `-nodefaults` so the only keyboard
# is the USB HID device; the PS/2 path is covered separately by
# `make interrupt-test`.
#
# The kernel must bring up the controller, enumerate the hub and its child,
# switch the keyboard to the report protocol (boot fallback is allowed by the
# driver but this gate requires the report path), register the disk as `usb0`,
# and complete a BOT/SCSI read/write/verify cycle over the fixture scratch
# region. The host then injects `help` through the QEMU monitor, hot-unplugs and
# re-plugs the storage device and the keyboard, types `help` again, and finally
# verifies the fixture image with create-storage-fixture.py --verify so every
# read-only sector must be unchanged.
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
build_dir="${BUILD_DIR:-build/usb-test}"
if [[ "$build_dir" != /* ]]; then build_dir="$repo_root/$build_dir"; fi
img_path="${OS_IMG:-$build_dir/os.img}"
if [[ "$img_path" != /* ]]; then img_path="$repo_root/$img_path"; fi
fixture_dir="$build_dir/fixture"
log_dir="$build_dir/log"
qemu_cmd="${QEMU:-qemu-system-x86_64}"
timeout_seconds="${USB_TEST_TIMEOUT_SECONDS:-120}"
memory_size="${SMOKE_MEMORY:-128M}"
fixture_size_mb="${USB_FIXTURE_MB:-4}"
monitor_port_override="${USB_TEST_MONITOR_PORT:-}"
qemu_pid=""
monitor_fd_open=0
monitor_port=""

if [[ ! "$timeout_seconds" =~ ^[1-9][0-9]*$ ]]; then
  echo "[usb-test] Invalid USB_TEST_TIMEOUT_SECONDS: $timeout_seconds" >&2
  exit 2
fi
if [[ ! "$fixture_size_mb" =~ ^[1-9][0-9]*$ ]]; then
  echo "[usb-test] Invalid USB_FIXTURE_MB: $fixture_size_mb" >&2
  exit 2
fi
if [[ -n "$monitor_port_override" && ! "$monitor_port_override" =~ ^[1-9][0-9]*$ ]]; then
  echo "[usb-test] Invalid USB_TEST_MONITOR_PORT: $monitor_port_override" >&2
  exit 2
fi
if [[ ! -f "$img_path" ]]; then
  echo "[usb-test] OS image not found: $img_path" >&2
  exit 2
fi
if [[ ! -x "$qemu_cmd" ]] && ! command -v "$qemu_cmd" >/dev/null 2>&1; then
  echo "[usb-test] QEMU executable not found: $qemu_cmd" >&2
  exit 2
fi

mkdir -p "$fixture_dir" "$log_dir"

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

count_matches() {
  local log="$1" marker="$2"
  grep -cF -- "$marker" "$log" 2>/dev/null || true
}

require_marker() {
  local log="$1" marker="$2"
  if ! grep -qF -- "$marker" "$log"; then
    echo "[usb-test] FAIL: missing marker '$marker' in $log" >&2
    echo "--- last 80 lines ---" >&2
    tail -n 80 "$log" >&2 || true
    return 1
  fi
}

require_pattern() {
  local log="$1" pattern="$2" description="$3"
  if ! grep -qE -- "$pattern" "$log"; then
    echo "[usb-test] FAIL: missing $description (pattern '$pattern')" >&2
    echo "--- last 80 lines ---" >&2
    tail -n 80 "$log" >&2 || true
    return 1
  fi
}

require_absent() {
  local log="$1" pattern="$2" description="$3"
  if grep -Eiq -- "$pattern" "$log"; then
    echo "[usb-test] FAIL: $description (matched '$pattern')" >&2
    grep -Ein -- "$pattern" "$log" | tail -n 20 >&2 || true
    return 1
  fi
}

wait_for_marker() {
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

wait_for_count() {
  local log="$1" marker="$2" want="$3" timeout="${4:-20}"
  local deadline=$((SECONDS + timeout))
  while (( SECONDS < deadline )); do
    if [[ "$(count_matches "$log" "$marker")" -ge "$want" ]]; then
      return 0
    fi
    if ! kill -0 "$qemu_pid" 2>/dev/null; then
      return 1
    fi
    sleep 0.25
  done
  return 1
}

wait_for_pattern() {
  local log="$1" pattern="$2" timeout="${3:-20}"
  local deadline=$((SECONDS + timeout))
  while (( SECONDS < deadline )); do
    if grep -qE -- "$pattern" "$log" 2>/dev/null; then
      return 0
    fi
    if ! kill -0 "$qemu_pid" 2>/dev/null; then
      return 1
    fi
    sleep 0.25
  done
  return 1
}

open_monitor() {
  local port="$1" attempt
  for attempt in $(seq 1 200); do
    # bash /dev/tcp opens a socket; the monitor is listening by then. Keep the
    # temporary stderr redirection scoped so later failures stay visible.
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
  sleep 0.25
}

monitor_cmd() {
  printf '%s\n' "$1" >&3
  sleep 0.5
}

run_profile() {
  local machine="$1"
  local serial_log="$log_dir/usb-$machine.log"
  local qemu_log="$log_dir/qemu-usb-$machine.log"
  local fixture="$fixture_dir/fixture-$machine.img"

  if [[ -n "$monitor_port_override" ]]; then
    monitor_port="$monitor_port_override"
  else
    monitor_port=$((21000 + ($$ % 20000)))
  fi

  python3 "$repo_root/scripts/python/create-storage-fixture.py" \
    --output "$fixture" --size-mb "$fixture_size_mb"

  echo "[usb-test] Booting $machine with qemu-xhci, usb-hub, usb-kbd and usb-storage"
  : > "$serial_log"
  {
    echo "Profile: SeaBIOS, $machine, TCG, qemu64, $memory_size RAM, fixture $fixture"
    echo "Topology: xhci root port 1 -> usb-hub -> usb-kbd (port 1.1); root port 2 -> usb-storage"
    "$qemu_cmd" --version | head -n 1
  } > "$qemu_log"

  "$qemu_cmd" \
    -machine "$machine" \
    -accel tcg \
    -cpu qemu64 \
    -nodefaults \
    -vga std \
    -drive "if=ide,index=0,media=disk,format=raw,file=$img_path" \
    -blockdev "driver=file,filename=$fixture,node-name=usbfix-file" \
    -blockdev "driver=raw,file=usbfix-file,node-name=usbfix" \
    -device qemu-xhci,id=xhci,p2=4,p3=4 \
    -device usb-hub,id=hub0,bus=xhci.0,port=1 \
    -device usb-kbd,id=kbd0,bus=xhci.0,port=1.1 \
    -device usb-storage,id=usbdisk0,drive=usbfix,bus=xhci.0,port=2 \
    -boot c \
    -m "$memory_size" \
    -display none \
    -monitor "tcp:127.0.0.1:$monitor_port,server,nowait" \
    -serial "file:$serial_log" \
    -no-reboot >>"$qemu_log" 2>&1 &
  qemu_pid=$!

  local deadline=$((SECONDS + timeout_seconds))
  local finished=0
  while (( SECONDS < deadline )); do
    if grep -qF "[shell] ready" "$serial_log" 2>/dev/null &&
       grep -qF "[usbtest] controller probe PASS" "$serial_log" 2>/dev/null &&
       grep -qF "[usbtest] enumeration PASS" "$serial_log" 2>/dev/null &&
       grep -qF "[usbtest] hub PASS" "$serial_log" 2>/dev/null &&
       grep -qF "[usbtest] HID report protocol PASS" "$serial_log" 2>/dev/null &&
       grep -qF "[usbtest] mass storage PASS" "$serial_log" 2>/dev/null &&
       grep -qF "[usbtest] MSC scratch verify PASS" "$serial_log" 2>/dev/null; then
      finished=1
      break
    fi
    if grep -qF "[usbtest] FAIL" "$serial_log" 2>/dev/null; then
      echo "[usb-test] FAIL: kernel self-test reported a failure on $machine" >&2
      tail -n 100 "$serial_log" >&2 || true
      return 1
    fi
    if grep -Eiq 'panic|triple fault|fatal exception|===EXC_START===' \
        "$serial_log" "$qemu_log" 2>/dev/null; then
      echo "[usb-test] FAIL: panic or fatal exception on $machine" >&2
      tail -n 100 "$serial_log" >&2 || true
      return 1
    fi
    if ! kill -0 "$qemu_pid" 2>/dev/null; then
      echo "[usb-test] FAIL: QEMU exited before USB bring-up finished on $machine" >&2
      tail -n 100 "$serial_log" >&2 || true
      tail -n 40 "$qemu_log" >&2 || true
      return 1
    fi
    sleep 0.25
  done

  if [[ "$finished" != 1 ]]; then
    kill "$qemu_pid" 2>/dev/null || true
    wait "$qemu_pid" 2>/dev/null || true
    qemu_pid=""
    echo "[usb-test] FAIL: timed out waiting for USB enumeration on $machine" >&2
    tail -n 100 "$serial_log" >&2 || true
    return 1
  fi

  if ! open_monitor "$monitor_port"; then
    echo "[usb-test] FAIL: could not connect to QEMU monitor on port $monitor_port" >&2
    return 1
  fi

  # Type "help" and press Return. With -nodefaults the only keyboard is the
  # USB HID device behind the hub, so the shell can only see these characters
  # through the xHCI interrupt-IN path.
  sendkey h
  sendkey e
  sendkey l
  sendkey p
  sendkey ret

  if ! wait_for_marker "$serial_log" "Commands:" 20; then
    echo "[usb-test] FAIL: USB HID keyboard input did not reach the shell on $machine" >&2
    tail -n 100 "$serial_log" >&2 || true
    return 1
  fi

  # Layout selection must cover the HID path: "keymap fr" is typed with US
  # positions, then "keymap" is typed with AZERTY positions (m sits on the
  # US-semicolon usage, a on the US-q usage). Finally switch back to US.
  for key in k e y m a p spc f r ret; do sendkey "$key"; done
  if ! wait_for_marker "$serial_log" "Keyboard layout: fr (AZERTY)" 20; then
    echo "[usb-test] FAIL: HID layout switch to fr did not reach the shell on $machine" >&2
    tail -n 100 "$serial_log" >&2 || true
    return 1
  fi
  for key in k e y semicolon q p ret; do sendkey "$key"; done
  if ! wait_for_count "$serial_log" "Available: us (QWERTY), fr (AZERTY)" 1 20; then
    echo "[usb-test] FAIL: AZERTY positions did not produce 'keymap' on $machine" >&2
    tail -n 100 "$serial_log" >&2 || true
    return 1
  fi
  for key in k e y semicolon q p spc u s ret; do sendkey "$key"; done
  if ! wait_for_count "$serial_log" "Keyboard layout: us (QWERTY)" 1 20; then
    echo "[usb-test] FAIL: HID layout switch back to us failed on $machine" >&2
    tail -n 100 "$serial_log" >&2 || true
    return 1
  fi

  # Storage hotplug: remove the disk, require the block device to disappear,
  # then add it back and require a new registration.
  monitor_cmd 'device_del usbdisk0'
  if ! wait_for_marker "$serial_log" "[usb] hotplug: root port 2 disconnected" 20; then
    echo "[usb-test] FAIL: storage disconnect was not observed on $machine" >&2
    tail -n 100 "$serial_log" >&2 || true
    return 1
  fi
  if ! wait_for_marker "$serial_log" "[usbmsc] usb0: detached" 20; then
    echo "[usb-test] FAIL: usb0 was not detached on $machine" >&2
    tail -n 100 "$serial_log" >&2 || true
    return 1
  fi

  monitor_cmd 'device_add usb-storage,id=usbdisk1,drive=usbfix,bus=xhci.0,port=2'
  if ! wait_for_marker "$serial_log" "[usb] hotplug: root port 2 connected" 20; then
    echo "[usb-test] FAIL: storage reconnect was not observed on $machine" >&2
    tail -n 100 "$serial_log" >&2 || true
    return 1
  fi
  if ! wait_for_marker "$serial_log" "[usbmsc] usb1: ready" 20; then
    echo "[usb-test] FAIL: storage was not re-registered on $machine" >&2
    tail -n 100 "$serial_log" >&2 || true
    return 1
  fi

  # Keyboard hotplug behind the hub: remove it, require the hub port to report
  # the disconnect, add it back and require a fresh report-protocol setup.
  monitor_cmd 'device_del kbd0'
  if ! wait_for_pattern "$serial_log" '\[usb\] hotplug: hub slot [0-9]+ port 1 disconnected' 20; then
    echo "[usb-test] FAIL: keyboard disconnect was not observed on $machine" >&2
    tail -n 100 "$serial_log" >&2 || true
    return 1
  fi

  monitor_cmd 'device_add usb-kbd,id=kbd1,bus=xhci.0,port=1.1'
  if ! wait_for_pattern "$serial_log" '\[usb\] hub slot [0-9]+ port 1: device attached' 20; then
    echo "[usb-test] FAIL: keyboard reconnect was not observed on $machine" >&2
    tail -n 100 "$serial_log" >&2 || true
    return 1
  fi
  if ! wait_for_count "$serial_log" "HID report keyboard ready" 2 20; then
    echo "[usb-test] FAIL: keyboard was not re-armed after hotplug on $machine" >&2
    tail -n 100 "$serial_log" >&2 || true
    return 1
  fi

  # The re-attached keyboard must still feed the shell.
  sendkey h
  sendkey e
  sendkey l
  sendkey p
  sendkey ret
  if ! wait_for_count "$serial_log" "Commands:" 2 20; then
    echo "[usb-test] FAIL: re-attached keyboard did not reach the shell on $machine" >&2
    tail -n 100 "$serial_log" >&2 || true
    return 1
  fi

  close_monitor
  kill "$qemu_pid" 2>/dev/null || true
  wait "$qemu_pid" 2>/dev/null || true
  qemu_pid=""

  require_marker "$serial_log" "[usb] xHCI controller found at"
  require_marker "$serial_log" "[usb] xHCI running"
  require_pattern "$serial_log" '\[usb\] slot [0-9]+: hub with [0-9]+ ports ready' \
    "hub descriptor setup"
  require_marker "$serial_log" "HID report keyboard ready"
  require_pattern "$serial_log" 'HID report protocol id=[0-9]+ len=[0-9]+' \
    "HID report-protocol setup"
  require_marker "$serial_log" "[usbtest] controller probe PASS"
  require_marker "$serial_log" "[usbtest] enumeration PASS"
  require_marker "$serial_log" "[usbtest] hub PASS"
  require_marker "$serial_log" "[usbtest] HID report protocol PASS"
  require_marker "$serial_log" "[usbtest] mass storage PASS"
  require_marker "$serial_log" "[usbtest] MSC read PASS"
  require_marker "$serial_log" "[usbtest] MSC write PASS"
  require_marker "$serial_log" "[usbtest] MSC scratch verify PASS"
  require_marker "$serial_log" "[shell] ready"
  require_marker "$serial_log" "[usbhid] key usage=0b ascii='h'"
  require_marker "$serial_log" "[usbhid] key usage=08 ascii='e'"
  require_marker "$serial_log" "[usbhid] key usage=0f ascii='l'"
  require_marker "$serial_log" "[usbhid] key usage=13 ascii='p'"
  require_marker "$serial_log" "[usbhid] key usage=28 code=0a"
  require_marker "$serial_log" "Commands:"
  require_marker "$serial_log" "Keyboard layout: fr (AZERTY)"
  require_marker "$serial_log" "Available: us (QWERTY), fr (AZERTY)"
  require_marker "$serial_log" "[usb] hotplug: root port 2 disconnected"
  require_marker "$serial_log" "[usb] hotplug: root port 2 connected"
  require_marker "$serial_log" "[usbmsc] usb0: detached"
  require_marker "$serial_log" "[usbmsc] usb1: ready"
  require_absent "$serial_log" '\[usbtest\] .*FAIL' "kernel self-test failure marker"
  require_absent "$serial_log" '\[kbd\] scancode=' "PS/2 keyboard marker in a USB-only profile"

  # The kernel wrote the documented scratch region; the verifier requires every
  # other sector to match the original fixture pattern exactly.
  if ! python3 "$repo_root/scripts/python/create-storage-fixture.py" \
      --verify "$fixture"; then
    echo "[usb-test] FAIL: USB fixture verification failed on $machine" >&2
    return 1
  fi

  echo "[usb-test] $machine profile passed"
}

run_profile q35

echo "[usb-test] PASS: xHCI bring-up, hub topology, report-protocol HID input, BOT/SCSI fixture I/O, hotplug and fixture verification"
