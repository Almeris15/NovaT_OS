#!/usr/bin/env bash
# S5/G12: boot from the OS image and persist data on a separate raw IDE disk.
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
build_dir="${BUILD_DIR:-build/vm-storage}"
[[ "$build_dir" == /* ]] || build_dir="$repo_root/$build_dir"
os_img="${OS_IMG:-$build_dir/os.img}"
[[ "$os_img" == /* ]] || os_img="$repo_root/$os_img"
qemu="${QEMU:-qemu-system-x86_64}"
memory="${SMOKE_MEMORY:-128M}"
timeout_seconds="${VM_STORAGE_TIMEOUT_SECONDS:-90}"
disk="$build_dir/persist.img"
bad_disk="$build_dir/persist-bad-super.img"
bad_version_disk="$build_dir/persist-bad-version.img"
backup_disk="$build_dir/persist-backup.img"
log_dir="$build_dir/log"
serial_log="$log_dir/persist-serial.log"
qemu_log="$log_dir/persist-qemu.log"
monitor_port=4471
qemu_pid=""
mkdir -p "$log_dir"

if [[ ! -f "$os_img" ]]; then
  echo "[vm-storage] OS image not found: $os_img" >&2
  exit 2
fi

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
  local log="$1" marker="$2" seconds="${3:-$timeout_seconds}"
  local deadline=$((SECONDS + seconds))
  while (( SECONDS < deadline )); do
    grep -Fq "$marker" "$log" 2>/dev/null && return 0
    if [[ -n "$qemu_pid" ]] && ! process_alive "$qemu_pid"; then
      echo "[vm-storage] QEMU exited while waiting for '$marker'" >&2
      tail -n 60 "$log" >&2 || true
      return 1
    fi
    sleep 0.1
  done
  echo "[vm-storage] timed out waiting for '$marker'" >&2
  tail -n 60 "$log" >&2 || true
  return 1
}

wait_marker_count() {
  local log="$1" marker="$2" count="$3" seconds="${4:-$timeout_seconds}"
  local deadline=$((SECONDS + seconds))
  while (( SECONDS < deadline )); do
    local seen
    seen="$(grep -Fc "$marker" "$log" 2>/dev/null || true)"
    (( ${seen:-0} >= count )) && return 0
    if [[ -n "$qemu_pid" ]] && ! process_alive "$qemu_pid"; then
      echo "[vm-storage] QEMU exited while waiting for '$marker' ($seen/$count)" >&2
      tail -n 60 "$log" >&2 || true
      return 1
    fi
    sleep 0.1
  done
  echo "[vm-storage] timed out waiting for '$marker' ($count occurrences)" >&2
  tail -n 60 "$log" >&2 || true
  return 1
}

monitor_send() {
  python3 - "$monitor_port" "$1" <<'PY'
import socket, sys, time
with socket.create_connection(("127.0.0.1", int(sys.argv[1])), timeout=3) as sock:
    sock.settimeout(0.2)
    try:
        sock.recv(4096)
    except OSError:
        pass
    sock.sendall((sys.argv[2] + "\n").encode())
    time.sleep(0.08)
PY
}

send_text() {
  local text="$1" char key
  for ((i=0; i<${#text}; i++)); do
    char="${text:i:1}"
    case "$char" in
      [a-z0-9]) key="$char" ;;
      ' ') key=spc ;;
      '/') key=slash ;;
      '.') key=dot ;;
      *) echo "[vm-storage] unsupported injected character: $char" >&2; return 2 ;;
    esac
    monitor_send "sendkey $key"
    sleep 0.05
  done
  monitor_send "sendkey ret"
}

start_vm() {
  local data_disk="$1" name="$2"
  serial_log="$log_dir/$name-serial.log"
  qemu_log="$log_dir/$name-qemu.log"
  : > "$serial_log"
  local -a args=(
    -machine q35 -accel tcg -cpu qemu64 -m "$memory"
    -drive "if=ide,index=0,media=disk,format=raw,file=$os_img"
    -boot c
  )
  if [[ -n "$data_disk" ]]; then
    args+=(-drive "if=ide,index=1,media=disk,format=raw,file=$data_disk")
  fi
  args+=(
    -device isa-debug-exit,iobase=0xf4,iosize=0x04
    -display none
    -monitor "tcp:127.0.0.1:$monitor_port,server=on,wait=off"
    -serial "file:$serial_log"
  )
  "$qemu" "${args[@]}" >"$qemu_log" 2>&1 &
  qemu_pid=$!
}

stop_vm() {
  if process_alive "$qemu_pid"; then
    kill "$qemu_pid" 2>/dev/null || true
  fi
  wait "$qemu_pid" 2>/dev/null || true
  qemu_pid=""
}

python3 "$repo_root/scripts/python/create-btrfs-fixture.py" \
  --output "$disk" --variant mutable --size-mb 32 --label NOVATVMROOT
python3 "$repo_root/scripts/python/create-btrfs-fixture.py" \
  --output "$bad_disk" --variant bad-super --size-mb 32 --label NOVATBADROOT
python3 "$repo_root/scripts/python/create-btrfs-fixture.py" \
  --output "$bad_version_disk" --variant mutable --alloc-version 3 \
  --size-mb 32 --label NOVATBADVERSION

echo "[vm-storage] Boot 1: mount volume, install/launch init, write marker"
start_vm "$disk" boot1
wait_marker "$serial_log" '[vm-storage] mounted '
wait_marker "$serial_log" '[vm-storage] installed /persist/init'
wait_marker "$serial_log" '[vm-storage] init loaded from /persist'
wait_marker "$serial_log" '[persist-init] running from /persist'
wait_marker "$serial_log" '[shell] ready'
wait_marker "$serial_log" '[vm-storage-test] write PASS'
send_text reboot
wait_marker "$serial_log" '[lifecycle] guest reboot requested'

deadline=$((SECONDS + timeout_seconds))
while (( SECONDS < deadline )); do
  boots="$(grep -Fc '[shell] ready' "$serial_log" 2>/dev/null || true)"
  (( boots >= 2 )) && break
  sleep 0.1
done
(( boots >= 2 )) || { echo "[vm-storage] guest reboot did not complete" >&2; exit 1; }
wait_marker "$serial_log" '[vm-storage-test] persistence PASS'
wait_marker_count "$serial_log" '[vm-storage] init loaded from /persist' 2
wait_marker_count "$serial_log" '[persist-init] running from /persist' 2
send_text shutdown
wait_marker "$serial_log" '[lifecycle] guest shutdown requested'
deadline=$((SECONDS + 10))
while (( SECONDS < deadline )) && process_alive "$qemu_pid"; do sleep 0.1; done
if process_alive "$qemu_pid"; then
  echo "[vm-storage] guest shutdown did not terminate QEMU" >&2
  exit 1
fi
wait "$qemu_pid" 2>/dev/null || true
qemu_pid=""

python3 "$repo_root/scripts/python/create-btrfs-fixture.py" \
  --verify-text "$disk" --text-name s5note \
  --expected-text s5persistencemarker

echo "[vm-storage] Boot 2: cold start and verify persisted marker/init"
start_vm "$disk" cold-boot
wait_marker "$serial_log" '[vm-storage-test] persistence PASS'
wait_marker "$serial_log" '[vm-storage] init loaded from /persist'
wait_marker "$serial_log" '[persist-init] running from /persist'
wait_marker "$serial_log" '[shell] ready'
send_text shutdown
wait_marker "$serial_log" '[lifecycle] guest shutdown requested'
deadline=$((SECONDS + 10))
while (( SECONDS < deadline )) && process_alive "$qemu_pid"; do sleep 0.1; done
if process_alive "$qemu_pid"; then
  echo "[vm-storage] cold-boot guest shutdown did not terminate QEMU" >&2
  exit 1
fi
wait "$qemu_pid" 2>/dev/null || true
qemu_pid=""

# Host-managed backup/rollback: booting a stopped-image copy must preserve the
# marker and the persistent init. This is the documented replacement model; no
# in-guest upgrade transaction is implied.
echo "[vm-storage] Backup profile: boot a copied data image"
cp "$disk" "$backup_disk"
start_vm "$backup_disk" backup
wait_marker "$serial_log" '[vm-storage-test] persistence PASS'
wait_marker "$serial_log" '[vm-storage] init loaded from /persist'
wait_marker "$serial_log" '[persist-init] running from /persist'
wait_marker "$serial_log" '[shell] ready'
send_text shutdown
wait_marker "$serial_log" '[lifecycle] guest shutdown requested'
deadline=$((SECONDS + 10))
while (( SECONDS < deadline )) && process_alive "$qemu_pid"; do sleep 0.1; done
if process_alive "$qemu_pid"; then
  echo "[vm-storage] backup guest shutdown did not terminate QEMU" >&2
  exit 1
fi
wait "$qemu_pid" 2>/dev/null || true
qemu_pid=""

# Missing volume: boot must remain available for recovery.
echo "[vm-storage] Recovery profile: no data disk"
start_vm "" no-volume
wait_marker "$serial_log" '[vm-storage] no persistent volume (second disk); recovery shell'
wait_marker "$serial_log" '[shell] ready'
if grep -Fq '[persist-init]' "$serial_log"; then
  echo "[vm-storage] init ran without a persistent volume" >&2
  exit 1
fi
stop_vm

# Corrupt root: mount must reject it and leave the disposable image untouched.
bad_before="$(sha256sum "$bad_disk" | awk '{print $1}')"
echo "[vm-storage] Recovery profile: corrupt superblock"
start_vm "$bad_disk" corrupt-volume
wait_marker "$serial_log" '[vm-storage] volume rejected; recovery shell'
wait_marker "$serial_log" '[shell] ready'
stop_vm
bad_after="$(sha256sum "$bad_disk" | awk '{print $1}')"
[[ "$bad_before" == "$bad_after" ]] || {
  echo "[vm-storage] rejected corrupt volume was modified" >&2
  exit 1
}

# Unsupported on-disk version: the allocator version is the compatibility gate
# for the NovaT format. A newer version must be rejected without modification.
version_before="$(sha256sum "$bad_version_disk" | awk '{print $1}')"
echo "[vm-storage] Recovery profile: unsupported on-disk version"
start_vm "$bad_version_disk" bad-version
wait_marker "$serial_log" '[btrfs] allocator: unsupported state version 3'
wait_marker "$serial_log" '[vm-storage] volume rejected; recovery shell'
wait_marker "$serial_log" '[shell] ready'
if grep -Fq '[persist-init]' "$serial_log"; then
  echo "[vm-storage] init ran from an unsupported volume version" >&2
  exit 1
fi
stop_vm
version_after="$(sha256sum "$bad_version_disk" | awk '{print $1}')"
[[ "$version_before" == "$version_after" ]] || {
  echo "[vm-storage] rejected versioned volume was modified" >&2
  exit 1
}

echo "[vm-storage] PASS: boot, init launch, guest reboot, cold/backup persistence, missing/corrupt/unsupported recovery"
