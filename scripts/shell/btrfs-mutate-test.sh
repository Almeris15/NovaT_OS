#!/usr/bin/env bash
# S2 Btrfs tree-mutation test.
#
# Creates a disposable writable fixture (label NOVATBTRFSMUT) that carries the
# NovaT allocator state block. Boot 1 mounts read-write, creates a directory and
# files, renames one entry, unlinks another, forces a leaf split, remounts and
# verifies the persisted tree. Boot 2 proves the state survives a cold boot,
# unlinks the split files to force a merge/repack, remounts and verifies. Boot 3
# proves the final state survives another cold boot. The host then checks the
# allocator state block and that the superblock generation advanced, and that the
# original S0 files are still readable.
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
build_dir="${BUILD_DIR:-build/btrfs-mutate-test}"
if [[ "$build_dir" != /* ]]; then build_dir="$repo_root/$build_dir"; fi
img_path="${OS_IMG:-$build_dir/os.img}"
if [[ "$img_path" != /* ]]; then img_path="$repo_root/$img_path"; fi
fixture_dir="$build_dir/fixtures"
log_dir="$build_dir/log"
fixture_path="$fixture_dir/mutable.img"
qemu_cmd="${QEMU:-qemu-system-x86_64}"
timeout_seconds="${BTRFS_MUTATE_TEST_TIMEOUT_SECONDS:-120}"
memory_size="${SMOKE_MEMORY:-128M}"
fixture_size_mb="${BTRFS_FIXTURE_MB:-32}"
fixture_generator="$repo_root/scripts/python/create-btrfs-fixture.py"
qemu_pid=""

if [[ ! "$timeout_seconds" =~ ^[1-9][0-9]*$ ]]; then
  echo "[btrfs-mutate-test] Invalid BTRFS_MUTATE_TEST_TIMEOUT_SECONDS: $timeout_seconds" >&2
  exit 2
fi
if [[ ! -f "$img_path" ]]; then
  echo "[btrfs-mutate-test] OS image not found: $img_path" >&2
  exit 2
fi
if [[ ! -x "$qemu_cmd" ]] && ! command -v "$qemu_cmd" >/dev/null 2>&1; then
  echo "[btrfs-mutate-test] QEMU executable not found: $qemu_cmd" >&2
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
    echo "[btrfs-mutate-test] FAIL: missing marker '$marker' in $log" >&2
    echo "--- last 120 lines ---" >&2
    tail -n 120 "$log" >&2 || true
    return 1
  fi
}

fatal_seen() {
  local log="$1"
  grep -Eiq 'panic|triple fault|fatal exception|===EXC_START===' "$log" 2>/dev/null
}

wait_for_marker() {
  local log="$1" marker="$2" seconds="$3" description="$4"
  local deadline=$((SECONDS + seconds))
  while (( SECONDS < deadline )); do
    if grep -qF -- "$marker" "$log" 2>/dev/null; then
      return 0
    fi
    if fatal_seen "$log"; then
      echo "[btrfs-mutate-test] FAIL: panic or fatal exception while waiting for $description" >&2
      tail -n 140 "$log" >&2 || true
      return 1
    fi
    if ! kill -0 "$qemu_pid" 2>/dev/null; then
      echo "[btrfs-mutate-test] FAIL: QEMU exited while waiting for $description" >&2
      tail -n 140 "$log" >&2 || true
      return 1
    fi
    sleep 0.25
  done
  echo "[btrfs-mutate-test] FAIL: timed out waiting for $description" >&2
  tail -n 140 "$log" >&2 || true
  return 1
}

run_boot() {
  local serial_log="$1"
  : > "$serial_log"
  "$qemu_cmd" \
    -machine q35 \
    -accel tcg \
    -cpu qemu64 \
    -drive "if=ide,index=0,media=disk,format=raw,file=$img_path" \
    -drive "if=ide,index=1,media=disk,format=raw,file=$fixture_path" \
    -boot c \
    -m "$memory_size" \
    -display none \
    -monitor none \
    -serial "file:$serial_log" \
    -no-reboot >>"$log_dir/qemu.log" 2>&1 &
  qemu_pid=$!
}

stop_qemu() {
  kill "$qemu_pid" 2>/dev/null || true
  wait "$qemu_pid" 2>/dev/null || true
  qemu_pid=""
}

echo "[btrfs-mutate-test] Creating writable fixture"
python3 "$fixture_generator" --output "$fixture_path" \
  --size-mb "$fixture_size_mb" --label NOVATBTRFSMUT --variant mutable
python3 "$fixture_generator" --verify "$fixture_path" --verify-variant mutable >/dev/null
python3 "$fixture_generator" --verify-alloc "$fixture_path" >/dev/null

: > "$log_dir/qemu.log"
{
  echo "Profile: q35, AHCI, TCG, qemu64, $memory_size RAM, S2 mutable fixture"
  "$qemu_cmd" --version | head -n 1
} > "$log_dir/versions.log"

boot1_log="$log_dir/boot1.log"
echo "[btrfs-mutate-test] Boot 1: create, rename, unlink, split, remount"
run_boot "$boot1_log"
wait_for_marker "$boot1_log" '[btrfs-mutate-test] PASS' \
  "$timeout_seconds" 'the S2 create phase'
stop_qemu

require_marker "$boot1_log" '[btrfs] Mounted label="NOVATBTRFSMUT"'
require_marker "$boot1_log" '[btrfs] Mounted read-write at /disk'
require_marker "$boot1_log" '[btrfs-mutate-test] mount read-write PASS'
require_marker "$boot1_log" '[btrfs-mutate-test] mkdir s2dir PASS'
require_marker "$boot1_log" '[btrfs-mutate-test] rename alpha -> beta PASS'
require_marker "$boot1_log" '[btrfs-mutate-test] unlink gamma PASS'
require_marker "$boot1_log" '[btrfs-mutate-test] create split files PASS'
require_marker "$boot1_log" '[btrfs-mutate-test] remount after create PASS'
require_marker "$boot1_log" '[btrfs-mutate-test] created state after remount PASS'
require_marker "$boot1_log" '[btrfs-mutate-test] PASS'
if fatal_seen "$boot1_log"; then
  echo "[btrfs-mutate-test] FAIL: fatal exception during boot 1" >&2
  exit 1
fi

echo "[btrfs-mutate-test] Verifying the on-disk tree after boot 1"
verify_tree_args=(--present beta.txt --absent alpha.txt --absent gamma.txt)
for index in 00 01 02 03 04 05 06 07 08 09 10 11; do
  verify_tree_args+=(--present "f$index")
done
python3 "$fixture_generator" --verify-tree "$fixture_path" \
  "${verify_tree_args[@]}" >/dev/null
python3 "$fixture_generator" --verify-extents "$fixture_path" >/dev/null

boot2_log="$log_dir/boot2.log"
echo "[btrfs-mutate-test] Boot 2: cold-boot check, unlink to merge, remount"
run_boot "$boot2_log"
wait_for_marker "$boot2_log" '[btrfs-mutate-test] PASS' \
  "$timeout_seconds" 'the S2 merge phase'
stop_qemu

require_marker "$boot2_log" '[btrfs-mutate-test] created state after cold boot PASS'
require_marker "$boot2_log" '[btrfs-mutate-test] unlink split files PASS'
require_marker "$boot2_log" '[btrfs-mutate-test] remount after unlink PASS'
require_marker "$boot2_log" '[btrfs-mutate-test] unlinked state after remount PASS'
require_marker "$boot2_log" '[btrfs-mutate-test] create after merge PASS'
require_marker "$boot2_log" '[btrfs-mutate-test] final remount PASS'
require_marker "$boot2_log" '[btrfs-mutate-test] final state PASS'
require_marker "$boot2_log" '[btrfs-mutate-test] PASS'
if fatal_seen "$boot2_log"; then
  echo "[btrfs-mutate-test] FAIL: fatal exception during boot 2" >&2
  exit 1
fi

echo "[btrfs-mutate-test] Verifying the on-disk tree after boot 2"
verify_tree_args=(--present beta.txt --present boot2.txt)
for index in 00 01 02 03 04 05 06 07 08 09 10 11; do
  verify_tree_args+=(--absent "f$index")
done
python3 "$fixture_generator" --verify-tree "$fixture_path" \
  "${verify_tree_args[@]}" >/dev/null
python3 "$fixture_generator" --verify-extents "$fixture_path" >/dev/null

boot3_log="$log_dir/boot3.log"
echo "[btrfs-mutate-test] Boot 3: final state after another cold boot"
run_boot "$boot3_log"
wait_for_marker "$boot3_log" '[btrfs-mutate-test] PASS' \
  "$timeout_seconds" 'the final cold-boot check'
stop_qemu

require_marker "$boot3_log" '[btrfs-mutate-test] final state after cold boot PASS'
require_marker "$boot3_log" '[btrfs-mutate-test] PASS'
if fatal_seen "$boot3_log"; then
  echo "[btrfs-mutate-test] FAIL: fatal exception during boot 3" >&2
  exit 1
fi

echo "[btrfs-mutate-test] Verifying the on-disk tree after boot 3"
verify_tree_args=(--present beta.txt --present boot2.txt)
for index in 00 01 02 03 04 05 06 07 08 09 10 11; do
  verify_tree_args+=(--absent "f$index")
done
python3 "$fixture_generator" --verify-tree "$fixture_path" \
  "${verify_tree_args[@]}" >/dev/null
python3 "$fixture_generator" --verify-extents "$fixture_path" >/dev/null

if grep -Eiq '\[btrfs-mutate-test\] .*FAIL' "$boot1_log" "$boot2_log" "$boot3_log"; then
  echo "[btrfs-mutate-test] FAIL: a self-test marker reported failure" >&2
  grep -E '\[btrfs-mutate-test\] .*FAIL' "$boot1_log" "$boot2_log" "$boot3_log" >&2 || true
  exit 1
fi

python3 "$fixture_generator" --verify-alloc "$fixture_path" \
  --min-generation 3 --require-commit >/dev/null

echo "[btrfs-mutate-test] PASS: create, rename, unlink, leaf split/merge, and remount persistence verified"
