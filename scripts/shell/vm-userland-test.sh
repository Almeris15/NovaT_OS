#!/usr/bin/env bash
# U2/G16: file management, persistence, media-error handling, and recovery.
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
build_dir="${BUILD_DIR:-build/vm-userland}"
[[ "$build_dir" == /* ]] || build_dir="$repo_root/$build_dir"
os_img="${OS_IMG:-$build_dir/os.img}"
[[ "$os_img" == /* ]] || os_img="$repo_root/$os_img"
qemu="${QEMU:-qemu-system-x86_64}"
memory="${SMOKE_MEMORY:-128M}"
disk="$build_dir/persist.img"
bad_disk="$build_dir/persist-bad-super.img"
full_disk="$build_dir/persist-full.img"
readonly_disk="$build_dir/persist-readonly.img"
readonly_os_img="${READONLY_OS_IMG:-$build_dir/readonly/os.img}"
[[ "$readonly_os_img" == /* ]] || readonly_os_img="$repo_root/$readonly_os_img"
log_dir="$build_dir/log"
serial_log="$log_dir/serial.log"
qemu_log="$log_dir/qemu.log"
monitor_port=4479
qemu_pid=""
mkdir -p "$log_dir"
[[ -f "$os_img" ]] || { echo "[vm-userland] missing OS image: $os_img" >&2; exit 2; }
[[ -f "$readonly_os_img" ]] || {
  echo "[vm-userland] missing read-only test OS image: $readonly_os_img" >&2
  exit 2
}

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
python3 "$repo_root/scripts/python/create-btrfs-fixture.py" \
  --output "$bad_disk" --variant bad-super --size-mb 32 --label NOVATU2BAD

start_vm() {
  local data_disk="${1-$disk}"
  local boot_image="${2-$os_img}"
  : > "$serial_log"
  local -a args=(
    -machine q35 -accel tcg -cpu qemu64 -m "$memory"
    -drive "if=ide,index=0,media=disk,format=raw,file=$boot_image"
    -boot c -display none
    -monitor "tcp:127.0.0.1:$monitor_port,server=on,wait=off"
    -serial "file:$serial_log"
  )
  if [[ -n "$data_disk" ]]; then
    args+=(-drive "if=ide,index=1,media=disk,format=raw,file=$data_disk")
  fi
  "$qemu" "${args[@]}" >"$qemu_log" 2>&1 &
  qemu_pid=$!
}
wait_for() {
  local marker="$1" deadline=$((SECONDS + 240))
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
wait_count() {
  local marker="$1" expected="$2" deadline=$((SECONDS + 240)) actual
  while (( SECONDS < deadline )); do
    actual="$(grep -Fc "$marker" "$serial_log" 2>/dev/null || true)"
    if (( actual >= expected )); then return 0; fi
    if ! kill -0 "$qemu_pid" 2>/dev/null; then
      echo "[vm-userland] QEMU exited waiting for $expected occurrences of '$marker'" >&2
      tail -n 80 "$serial_log" >&2 || true
      exit 1
    fi
    sleep 0.1
  done
  echo "[vm-userland] timeout waiting for $expected occurrences of '$marker'" >&2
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
      '>') key=shift-dot ;;
      '|') key=shift-backslash ;;
      ' ') key=spc ;;
      *) echo "[vm-userland] unsupported injected character: $ch" >&2; exit 2 ;;
    esac
    send_key "$key"
  done
  if [[ "${2:-submit}" == "submit" ]]; then send_key ret; fi
}

echo "[vm-userland] Boot 1: edit, save, return to shell, then copy"
start_vm
wait_for '[shell] ready'
send_text 'touch /persist/u2-temp'
wait_for '[shell-test] command=touch'
wait_for '[shell-test] touch path=/persist/u2-temp'
wait_for '[shell-test] touch path writable=1'
wait_for '[shell-test] touch create rc=0'
wait_for '[btrfs] create: /persist/u2-temp'
send_text 'hel' partial
send_key tab
send_key ret
wait_for 'Commands:'
send_key up
send_key ret
wait_count 'Commands:' 2
send_text 'mv /persist/u2-temp /persist/u2-renamed'
wait_for '[shell-test] command=mv'
wait_for '[btrfs] rename: /persist/u2-temp -> /persist/u2-renamed'
send_text 'ls /persist'
wait_for '[shell-test] command=ls'
wait_for '[btrfs]  - u2-renamed'
send_text 'rm /persist/u2-renamed'
wait_for '[shell-test] command=rm'
wait_for '[btrfs] unlink: /persist/u2-renamed'
send_text 'exec /bin/editor'
wait_for 'NovaT Editor v1.0'
send_text 'n u2 editor persisted'
send_text 'f editor'
wait_for '1: u2 editor persisted'
send_text 'd 1'
send_text u
wait_for 'Undo: deleted line restored'
send_text 'e 1 temporary edit'
send_text u
wait_for 'Undo: previous line restored'
send_text 's /persist/u2.txt'
send_text q
wait_for 'Saved 1 lines (20 bytes) to /persist/u2.txt'
wait_count '[shell] ready' 2
send_text 'exec /bin/editor /persist/u2.txt'
wait_for 'Loaded 1 lines from /persist/u2.txt'
send_text 'e 1 temporary rewrite'
send_text u
wait_for 'Undo: previous line restored'
send_text 'e 1 u2 editor rewritten'
send_text 's /persist/u2.txt'
wait_for 'Saved 1 lines (20 bytes) to /persist/u2.txt'
send_text q
wait_count '[shell] ready' 3
send_text 'cp /persist/u2.txt /persist/u2-shell-copy'
wait_for 'Copied /persist/u2.txt to /persist/u2-shell-copy'
send_text 'stat /persist/u2-shell-c' partial
send_key tab
send_key ret
wait_for 'File: /persist/u2-shell-copy'
send_text 'echo pwd /persist/f2-script'
send_text 'source /persist/f2-script'
wait_for 'Running script: /persist/f2-script'
wait_for '[script] pwd'
send_text 'rm /persist/f2-script'
wait_for '[btrfs] unlink: /persist/f2-script'
send_text 'echo piped | grep piped -'
wait_for 'piped'
send_text 'ls /persist | grep u2.txt -'
wait_for 'u2.txt'
send_text 'echo redirected > /persist/f2-redir'
send_text 'echo appended >> /persist/f2-redir'
send_text 'grep appended /persist/f2-redir'
wait_for 'appended'
send_text 'chmod 600 /persist/f2-redir'
wait_for '[btrfs] chmod: /persist/f2-redir mode=0x180'
send_text 'stat /persist/f2-redir'
wait_for 'Mode: 0x180'
send_text 'chmod 644 /persist/f2-redir'
send_text 'rm /persist/f2-redir'
wait_for '[btrfs] unlink: /persist/f2-redir'
send_text 'ls /persist > /persist/f2-listing'
send_text 'grep u2.txt /persist/f2-listing'
wait_for '/persist/f2-listing:u2.txt'
send_text 'rm /persist/f2-listing'
wait_for '[btrfs] unlink: /persist/f2-listing'
send_text 'grep u2 /persist/u2-shell-copy'
wait_for '/persist/u2-shell-copy:u2 editor rewritten'
send_text 'find /persist u2-shell-copy'
wait_for '/persist/u2-shell-copy'
send_text 'du /persist/u2-shell-copy'
wait_for '/persist/u2-shell-copy'
send_text 'rm /persist/u2-shell-copy'
wait_for '[btrfs] unlink: /persist/u2-shell-copy'
send_text 'exec /bin/fileutil copy /persist/u2.txt /persist/u2-copy.txt'
wait_for 'Copied '
wait_count '[shell] ready' 4
send_text 'exec /bin/fileutil ls /persist'
wait_for 'u2-copy.txt'
wait_count '[shell] ready' 5
send_text 'exec /bin/fileutil mv /persist/u2-copy.txt /persist/u2-moved.txt'
wait_for 'Moved /persist/u2-copy.txt to /persist/u2-moved.txt'
wait_count '[shell] ready' 6
send_text 'exec /bin/fileutil ls /persist'
wait_for 'u2-moved.txt'
wait_count '[shell] ready' 7
send_text 'exec /bin/fileutil mv /persist/u2-moved.txt /persist/u2-copy.txt'
wait_for 'Moved /persist/u2-moved.txt to /persist/u2-copy.txt'
wait_count '[shell] ready' 8
send_text 'exec /bin/fileutil rm /persist/u2-copy.txt'
wait_for 'Removed /persist/u2-copy.txt'
wait_count '[shell] ready' 9
send_text 'exec /bin/fileutil copy /persist/u2.txt /persist/u2-copy.txt'
wait_for 'Copied '
wait_count '[shell] ready' 10
send_text 'exec /bin/fileutil ls'
wait_for '[fileutil] ls /persist'
wait_for 'directory entries'
wait_count '[shell] ready' 11
send_text 'exec /bin/fileutil copy /dev/fail-read /persist/u2-fail-read.txt'
wait_for '[devfs] injected read fault: /dev/fail-read'
wait_for 'Error: read failed'
wait_count '[shell] ready' 12
send_text 'exec /bin/fileutil copy /persist/u2.txt /dev/fail-write'
wait_for '[devfs] injected write fault: /dev/fail-write'
wait_for 'Error: Write failed'
wait_count '[shell] ready' 13
send_text 'exec /bin/fileutil copy /persist /persist/u2-dir.txt'
wait_for 'Error: Cannot open source /persist'
wait_count '[shell] ready' 14
send_text 'exec /bin/fileutil truncate /persist/u2-missing.txt'
wait_for 'Error: Cannot truncate /persist/u2-missing.txt'
wait_count '[shell] ready' 15
send_text 'exec /bin/fault'
wait_for '[fault] dereferencing unmapped user address'
wait_for '[vmm] User fault outside stack region'
wait_count '[shell] ready' 16
send_text 'exec /bin/fileutil size /persist/u2.txt'
wait_for '/persist/u2.txt: 20 bytes'
wait_count '[shell] ready' 17
send_text 'cat /persist/u2.txt | cat - | grep rewritten -'
wait_for 'u2 editor rewritten'
send_text 'exec /bin/fileutil fill /persist/u2-big.txt 8388608 1024'
wait_for '[fileutil] wrote 8388608 bytes (8192 lines, line=1024) to /persist/u2-big.txt'
wait_count '[shell] ready' 18
send_text 'exec /bin/editor /persist/u2-big.txt'
wait_for 'Loaded 8192 lines from /persist/u2-big.txt'
send_text 's /persist/u2-big.txt'
wait_for 'Saved 8192 lines (8388608 bytes) to /persist/u2-big.txt'
send_text q
wait_count '[shell] ready' 19
send_text 'exec /bin/fileutil fill /persist/f2-stream.txt 131072 1024'
wait_for '[fileutil] wrote 131072 bytes (128 lines, line=1024) to /persist/f2-stream.txt'
wait_count '[shell] ready' 20
send_text 'cat /persist/f2-stream.txt > /persist/f2-stream-copy.txt'
send_text 'exec /bin/fileutil size /persist/f2-stream-copy.txt'
wait_for '/persist/f2-stream-copy.txt: 131072 bytes'
wait_count '[shell] ready' 21
send_text 'cat /persist/f2-stream.txt | cat - | grep adgj -'
wait_for 'L00000000:'
send_text 'echo bootsvc /persist/init > /persist/services.conf'
send_text 'echo svc /bin/svcdemo alpha beta >> /persist/services.conf'
send_text 'cat /persist/services.conf'
wait_for 'bootsvc /persist/init'
wait_for 'svc /bin/svcdemo alpha beta'

stop_vm

echo "[vm-userland] Boot 2: cold-boot, return to shell, copy again, and service manager"
start_vm
wait_for '[shell] ready'
wait_for '[service] started bootsvc'
wait_for '[service] started svc'
send_text 'exec /bin/fileutil copy /persist/u2-copy.txt /persist/u2-cold.txt'
wait_for 'Copied '
wait_count '[shell] ready' 2
send_text 'exec /bin/fileutil copy /dev/no-such-device /persist/u2-device-error.txt'
wait_for 'Error: Cannot open source /dev/no-such-device'
wait_count '[shell] ready' 3
send_text 'service list'
wait_for '[bootsvc] state=stopped'
wait_for '[svc] state=running'
send_text 'service log bootsvc'
wait_for '[persist-init] running from /persist'
wait_for '[persist-init] user-mode launch PASS'
send_text 'service log svc'
wait_for '[svcdemo] started alpha beta'
send_text 'service stop svc'
wait_for 'service: stopped svc'
send_text 'service list'
wait_for '[svc] state=stopped'
send_text 'service start svc'
wait_for 'service: started svc'
send_text 'service restart svc'
wait_for 'service: restarted svc'
send_text 'service list'
wait_count '[svc] state=running' 2
send_text 'service log svc'
wait_count '[svcdemo] started alpha beta' 2
send_text 'service stop svc'
wait_count 'service: stopped svc' 3
stop_vm

python3 "$repo_root/scripts/python/create-btrfs-fixture.py" \
  --verify-text "$disk" --text-name u2-cold.txt \
  --expected-text $'u2 editor rewritten\n'
python3 "$repo_root/scripts/python/create-btrfs-fixture.py" \
  --verify-fill "$disk" --fill-name u2-big.txt \
  --fill-bytes 8388608 --fill-line-len 1024
python3 "$repo_root/scripts/python/create-btrfs-fixture.py" \
  --verify-fill "$disk" --fill-name f2-stream.txt \
  --fill-bytes 131072 --fill-line-len 1024
python3 "$repo_root/scripts/python/create-btrfs-fixture.py" \
  --verify-fill "$disk" --fill-name f2-stream-copy.txt \
  --fill-bytes 131072 --fill-line-len 1024
python3 "$repo_root/scripts/python/create-btrfs-fixture.py" \
  --verify-text "$disk" --text-name services.conf \
  --expected-text $'bootsvc /persist/init\nsvc /bin/svcdemo alpha beta\n'
python3 "$repo_root/scripts/python/create-btrfs-fixture.py" \
  --verify-text "$disk" --text-name log/bootsvc.log \
  --expected-text $'[persist-init] running from /persist\n[persist-init] user-mode launch PASS\n'
python3 "$repo_root/scripts/python/create-btrfs-fixture.py" \
  --verify-text "$disk" --text-name log/svc.log \
  --expected-text $'[svcdemo] started alpha beta\n'

cp "$disk" "$full_disk"
python3 "$repo_root/scripts/python/create-btrfs-fixture.py" \
  --exhaust-allocator "$full_disk"
full_before="$(sha256sum "$full_disk" | awk '{print $1}')"

echo "[vm-userland] Boot 3: exhausted allocator rejects save without data loss"
start_vm "$full_disk"
wait_for '[vm-storage] mounted ahci1 read-write at /persist'
wait_for '[shell] ready'
send_text 'exec /bin/editor'
wait_for 'NovaT Editor v1.0'
send_text 'n attempted overwrite'
send_text 's /persist/u2.txt'
wait_for 'Error: Cannot create temporary save for /persist/u2.txt'
send_text q
wait_count '[shell] ready' 2
send_text 'exec /bin/fileutil copy /persist/u2.txt /persist/u2.txt'
wait_for 'Error: Cannot open destination /persist/u2.txt'
wait_count '[shell] ready' 3
send_text 'exec /bin/fileutil truncate /persist/u2.txt'
wait_for 'Error: Cannot truncate /persist/u2.txt'
wait_count '[shell] ready' 4
stop_vm
[[ "$full_before" == "$(sha256sum "$full_disk" | awk '{print $1}')" ]]
python3 "$repo_root/scripts/python/create-btrfs-fixture.py" \
  --verify-text "$full_disk" --text-name u2.txt \
  --expected-text $'u2 editor rewritten\n'

cp "$disk" "$readonly_disk"
readonly_before="$(sha256sum "$readonly_disk" | awk '{print $1}')"

echo "[vm-userland] Boot 4: read-only volume rejects save without mutation"
start_vm "$readonly_disk" "$readonly_os_img"
wait_for '[vm-storage] mounted ahci1 read-only at /persist'
wait_for '[shell] ready'
send_text 'exec /bin/editor'
wait_for 'NovaT Editor v1.0'
send_text 'n attempted overwrite'
send_text 's /persist/u2.txt'
wait_for 'Error: Cannot create temporary save for /persist/u2.txt'
send_text q
wait_count '[shell] ready' 2
send_text 'exec /bin/fileutil copy /persist/u2.txt /persist/u2.txt'
wait_for 'Error: Cannot open destination /persist/u2.txt'
wait_count '[shell] ready' 3
send_text 'exec /bin/fileutil truncate /persist/u2.txt'
wait_for 'Error: Cannot truncate /persist/u2.txt'
wait_count '[shell] ready' 4
stop_vm
[[ "$readonly_before" == "$(sha256sum "$readonly_disk" | awk '{print $1}')" ]]
python3 "$repo_root/scripts/python/create-btrfs-fixture.py" \
  --verify-text "$readonly_disk" --text-name u2.txt \
  --expected-text $'u2 editor rewritten\n'

echo "[vm-userland] Boot 5: missing data disk keeps recovery shell usable"
start_vm ""
wait_for '[vm-storage] no persistent volume (second disk); recovery shell'
wait_for '[shell] ready'
send_text 'exec /bin/editor'
wait_for 'NovaT Editor v1.0'
send_text q
wait_count '[shell] ready' 2
stop_vm

echo "[vm-userland] Boot 6: rejected data disk keeps recovery shell usable"
start_vm "$bad_disk"
wait_for '[vm-storage] volume rejected; recovery shell'
wait_for '[shell] ready'
send_text 'exec /bin/editor'
wait_for 'NovaT Editor v1.0'
send_text q
wait_count '[shell] ready' 2
stop_vm

echo "[vm-userland] PASS: userland listing, file management, persistence, injected device I/O faults, user-fault shell recovery, full/read-only write rejection, missing/corrupt-volume recovery"
