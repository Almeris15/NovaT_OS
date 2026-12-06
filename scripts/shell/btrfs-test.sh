#!/usr/bin/env bash
# S0 Btrfs read-path test.
#
# Boots a BTRFS_TEST=1 image on q35/AHCI with one valid Btrfs fixture and four
# fault-injected variants. The kernel must mount the valid image, read a nested
# path, verify metadata and data checksums, and reject each corrupt or
# unsupported image without panicking. After that, the shell is driven through
# the monitor to mount the fixture read-only and exercise `ls`, `stat` and `cat`
# over the VFS. The fixtures must be byte-identical after the boot.
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
build_dir="${BUILD_DIR:-build/btrfs-test}"
if [[ "$build_dir" != /* ]]; then build_dir="$repo_root/$build_dir"; fi
img_path="${OS_IMG:-$build_dir/os.img}"
if [[ "$img_path" != /* ]]; then img_path="$repo_root/$img_path"; fi
fixture_dir="$build_dir/fixtures"
log_dir="$build_dir/log"
qemu_cmd="${QEMU:-qemu-system-x86_64}"
timeout_seconds="${BTRFS_TEST_TIMEOUT_SECONDS:-120}"
memory_size="${SMOKE_MEMORY:-128M}"
fixture_size_mb="${BTRFS_FIXTURE_MB:-32}"
qemu_pid=""
monitor_port="${BTRFS_TEST_MONITOR_PORT:-4445}"
fixture_generator="$repo_root/scripts/python/create-btrfs-fixture.py"

if [[ ! "$timeout_seconds" =~ ^[1-9][0-9]*$ ]]; then
  echo "[btrfs-test] Invalid BTRFS_TEST_TIMEOUT_SECONDS: $timeout_seconds" >&2
  exit 2
fi
if [[ ! "$fixture_size_mb" =~ ^[1-9][0-9]*$ ]]; then
  echo "[btrfs-test] Invalid BTRFS_FIXTURE_MB: $fixture_size_mb" >&2
  exit 2
fi
if [[ ! -f "$img_path" ]]; then
  echo "[btrfs-test] OS image not found: $img_path" >&2
  exit 2
fi
if [[ ! -x "$qemu_cmd" ]] && ! command -v "$qemu_cmd" >/dev/null 2>&1; then
  echo "[btrfs-test] QEMU executable not found: $qemu_cmd" >&2
  exit 2
fi

mkdir -p "$fixture_dir" "$log_dir"

cleanup() {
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
    echo "[btrfs-test] FAIL: missing marker '$marker' in $log" >&2
    echo "--- last 80 lines ---" >&2
    tail -n 80 "$log" >&2 || true
    return 1
  fi
}

fixtures=(
  "good:NOVATBTRFSGOOD:good"
  "super:NOVATBTRFSSUPER:bad-super"
  "feat:NOVATBTRFSFEAT:unsupported"
  "node:NOVATBTRFSNODE:bad-node"
  "data:NOVATBTRFSDATA:bad-data"
)

create_fixtures() {
  for entry in "${fixtures[@]}"; do
    IFS=: read -r name label variant <<<"$entry"
    local path="$fixture_dir/$name.img"
    python3 "$fixture_generator" --output "$path" \
      --size-mb "$fixture_size_mb" --label "$label" --variant "$variant"
    python3 "$fixture_generator" --verify "$path" --verify-variant "$variant" >/dev/null
  done
}

hash_fixtures() {
  for entry in "${fixtures[@]}"; do
    IFS=: read -r name _ _ <<<"$entry"
    sha256sum "$fixture_dir/$name.img"
  done
}

serial_log="$log_dir/btrfs.log"
qemu_log="$log_dir/qemu-btrfs.log"

echo "[btrfs-test] Creating fixtures"
create_fixtures
hash_fixtures > "$fixture_dir/before.sha256"

drive_args=(-drive "if=ide,index=0,media=disk,format=raw,file=$img_path")
index=1
for entry in "${fixtures[@]}"; do
  IFS=: read -r name _ _ <<<"$entry"
  # ATA/AHCI devices cannot be backed by a QEMU read-only node, so read-only
  # behaviour is enforced by the kernel mount and verified by the fixture
  # hashes below.
  drive_args+=(-drive "if=ide,index=$index,media=disk,format=raw,file=$fixture_dir/$name.img")
  index=$((index + 1))
done

echo "[btrfs-test] Booting q35/AHCI profile"
: > "$serial_log"
{
  echo "Profile: q35, AHCI, TCG, qemu64, $memory_size RAM, 1 valid + 4 fault fixtures"
  "$qemu_cmd" --version | head -n 1
} > "$qemu_log"

"$qemu_cmd" \
  -machine q35 \
  -accel tcg \
  -cpu qemu64 \
  "${drive_args[@]}" \
  -boot c \
  -m "$memory_size" \
  -display none \
  -monitor "tcp:127.0.0.1:$monitor_port,server=on,wait=off" \
  -serial "file:$serial_log" \
  -no-reboot >>"$qemu_log" 2>&1 &
qemu_pid=$!

fatal_seen() {
  grep -Eiq 'panic|triple fault|fatal exception|===EXC_START===' \
    "$serial_log" "$qemu_log" 2>/dev/null
}

wait_for_marker() {
  local marker="$1" seconds="$2" description="$3"
  local deadline=$((SECONDS + seconds))
  while (( SECONDS < deadline )); do
    if grep -qF -- "$marker" "$serial_log" 2>/dev/null; then
      return 0
    fi
    if grep -qF -- "[btrfs-test] FAIL" "$serial_log" 2>/dev/null; then
      echo "[btrfs-test] FAIL: kernel self-test reported a failure" >&2
      tail -n 100 "$serial_log" >&2 || true
      return 1
    fi
    if fatal_seen; then
      echo "[btrfs-test] FAIL: panic or fatal exception" >&2
      tail -n 100 "$serial_log" >&2 || true
      return 1
    fi
    if ! kill -0 "$qemu_pid" 2>/dev/null; then
      echo "[btrfs-test] FAIL: QEMU exited while waiting for $description" >&2
      tail -n 100 "$serial_log" >&2 || true
      return 1
    fi
    sleep 0.25
  done
  echo "[btrfs-test] FAIL: timed out waiting for $description" >&2
  tail -n 100 "$serial_log" >&2 || true
  return 1
}

wait_for_marker '[btrfs-test] PASS' "$timeout_seconds" 'the kernel self-test'

# Drive the shell: mount the valid fixture read-only, then use ls/stat/cat
# through the VFS so the gate covers the same path an interactive session uses.
send_key() {
  printf 'sendkey %s\n' "$1" >&3
  sleep 0.10
}
send_text() {
  local text="$1" i ch key
  for (( i=0; i<${#text}; i++ )); do
    ch="${text:i:1}"
    case "$ch" in
      [a-z0-9]) key="$ch" ;;
      '/') key='slash' ;;
      '.') key='dot' ;;
      ' ') key='spc' ;;
      '-') key='minus' ;;
      *) key='' ;;
    esac
    [[ -n "$key" ]] && send_key "$key"
  done
  send_key ret
}

wait_for_marker '[shell] ready' 30 'the shell prompt'
if ! exec 3<>"/dev/tcp/127.0.0.1/$monitor_port" 2>/dev/null; then
  echo "[btrfs-test] FAIL: cannot connect to the QEMU monitor" >&2
  exit 1
fi
send_text 'mount ahci1 /disk'
sleep 0.5
send_text 'ls /disk'
sleep 0.5
send_text 'stat /disk/hello.txt'
sleep 0.5
send_text 'cat /disk/hello.txt'
exec 3>&- 2>/dev/null || true

wait_for_marker 'Size: 23 bytes' 30 'the shell stat command'

kill "$qemu_pid" 2>/dev/null || true
wait "$qemu_pid" 2>/dev/null || true
qemu_pid=""

require_marker "$serial_log" '[btrfs] Mounted label="NOVATBTRFSGOOD"'
require_marker "$serial_log" "[btrfs-test] mount PASS"
require_marker "$serial_log" "[btrfs-test] superblock checksum PASS"
require_marker "$serial_log" "[btrfs-test] chunk map PASS"
require_marker "$serial_log" "[btrfs-test] root tree PASS"
require_marker "$serial_log" "[btrfs-test] path resolution PASS"
require_marker "$serial_log" "[btrfs-test] readdir PASS"
require_marker "$serial_log" "[btrfs-test] cat hello.txt PASS"
require_marker "$serial_log" "[btrfs-test] nested path PASS"
require_marker "$serial_log" "[btrfs-test] large file PASS"
require_marker "$serial_log" "[btrfs-test] data checksum PASS"
require_marker "$serial_log" "[btrfs-test] seek PASS"
require_marker "$serial_log" "[btrfs-test] sparse hole PASS"
require_marker "$serial_log" "[btrfs-test] stat PASS"
require_marker "$serial_log" "[btrfs-test] corrupt superblock rejected"
require_marker "$serial_log" "[btrfs-test] unsupported features rejected"
require_marker "$serial_log" "[btrfs-test] corrupt metadata rejected"
require_marker "$serial_log" "[btrfs-test] corrupt data rejected"
require_marker "$serial_log" "[btrfs-test] PASS"

# Directory listing content.
require_marker "$serial_log" "[btrfs]  - hello.txt"
require_marker "$serial_log" "[btrfs]  - big.bin"
require_marker "$serial_log" "[btrfs]  - docs (inode=258, dir)"
require_marker "$serial_log" "[btrfs] readdir: 4 entries"

# Shell-level VFS path: mount, stat and cat.
require_marker "$serial_log" 'mount: ahci1 mounted read-only at /disk (label "NOVATBTRFSGOOD")'
require_marker "$serial_log" 'File: /disk/hello.txt'
require_marker "$serial_log" 'NovaT btrfs fixture v1'
require_marker "$serial_log" "Size: 23 bytes"

# Each rejection must be reported for the intended reason.
require_marker "$serial_log" "[btrfs] Superblock checksum mismatch"
require_marker "$serial_log" "[btrfs] Unsupported incompatible features"
require_marker "$serial_log" "[btrfs] Node checksum mismatch"
require_marker "$serial_log" "[btrfs] Data checksum mismatch"

if grep -Eiq '\[btrfs-test\] .*FAIL|\[btrfs-test\] FAIL' "$serial_log"; then
  echo "[btrfs-test] FAIL: a self-test marker reported failure" >&2
  grep -E '\[btrfs-test\] .*FAIL' "$serial_log" >&2 || true
  exit 1
fi

if ! hash_fixtures | diff -u "$fixture_dir/before.sha256" - >/dev/null; then
  echo "[btrfs-test] FAIL: a fixture changed during the boot" >&2
  hash_fixtures | diff -u "$fixture_dir/before.sha256" - >&2 || true
  exit 1
fi

echo "[btrfs-test] PASS: Btrfs read path, VFS shell path and rejection paths verified"
