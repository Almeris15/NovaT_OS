#!/usr/bin/env bash
# S3 Btrfs data-path test.
#
# Creates a disposable writable fixture (label NOVATBTRFSDATA). Boot 1 writes and
# fsyncs a file, then stages a replacement at the journal commit point without
# applying it. The host kills QEMU and checks that the on-disk tree still holds
# the old data. Boot 2 replays the committed transaction, appends and truncates,
# exercises the A1 range path (1 MiB and 8 MiB files, offset overwrite, append,
# truncate, unlink), writes a persistent 12 MiB file above the old cap, and
# stages the last chunk of a multi-chunk file before halting. Boot 3 replays
# that chunk and verifies every file; boot 4 is a cold boot that must see the
# same data and checksums. The host independently walks
# the filesystem and checksum trees after every boot and confirms the allocator
# state advanced.
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
build_dir="${BUILD_DIR:-build/btrfs-data-test}"
if [[ "$build_dir" != /* ]]; then build_dir="$repo_root/$build_dir"; fi
img_path="${OS_IMG:-$build_dir/os.img}"
if [[ "$img_path" != /* ]]; then img_path="$repo_root/$img_path"; fi
fixture_dir="$build_dir/fixtures"
log_dir="$build_dir/log"
fixture_path="$fixture_dir/data.img"
qemu_cmd="${QEMU:-qemu-system-x86_64}"
timeout_seconds="${BTRFS_DATA_TEST_TIMEOUT_SECONDS:-240}"
memory_size="${SMOKE_MEMORY:-128M}"
fixture_size_mb="${BTRFS_FIXTURE_MB:-32}"
fixture_generator="$repo_root/scripts/python/create-btrfs-fixture.py"
qemu_pid=""

if [[ ! "$timeout_seconds" =~ ^[1-9][0-9]*$ ]]; then
  echo "[btrfs-data-test] Invalid BTRFS_DATA_TEST_TIMEOUT_SECONDS: $timeout_seconds" >&2
  exit 2
fi
if [[ ! -f "$img_path" ]]; then
  echo "[btrfs-data-test] OS image not found: $img_path" >&2
  exit 2
fi
if [[ ! -x "$qemu_cmd" ]] && ! command -v "$qemu_cmd" >/dev/null 2>&1; then
  echo "[btrfs-data-test] QEMU executable not found: $qemu_cmd" >&2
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
    echo "[btrfs-data-test] FAIL: missing marker '$marker' in $log" >&2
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
      echo "[btrfs-data-test] FAIL: panic or fatal exception while waiting for $description" >&2
      tail -n 140 "$log" >&2 || true
      return 1
    fi
    if ! kill -0 "$qemu_pid" 2>/dev/null; then
      echo "[btrfs-data-test] FAIL: QEMU exited while waiting for $description" >&2
      tail -n 140 "$log" >&2 || true
      return 1
    fi
    sleep 0.25
  done
  echo "[btrfs-data-test] FAIL: timed out waiting for $description" >&2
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

echo "[btrfs-data-test] Creating writable data fixture"
python3 "$fixture_generator" --output "$fixture_path" \
  --size-mb "$fixture_size_mb" --label NOVATBTRFSDATA --variant mutable
python3 "$fixture_generator" --verify "$fixture_path" --verify-variant mutable >/dev/null
python3 "$fixture_generator" --verify-alloc "$fixture_path" >/dev/null

: > "$log_dir/qemu.log"
{
  echo "Profile: q35, AHCI, TCG, qemu64, $memory_size RAM, S3 data fixture"
  "$qemu_cmd" --version | head -n 1
} > "$log_dir/versions.log"

boot1_log="$log_dir/boot1.log"
echo "[btrfs-data-test] Boot 1: write, fsync, then stop at the commit point"
run_boot "$boot1_log"
wait_for_marker "$boot1_log" '[btrfs-data-test] CRASH_AFTER_COMMIT' \
  "$timeout_seconds" 'the commit-point marker'
stop_qemu

require_marker "$boot1_log" '[btrfs] Mounted label="NOVATBTRFSDATA"'
require_marker "$boot1_log" '[btrfs] Mounted read-write at /disk'
require_marker "$boot1_log" '[btrfs-data-test] mount read-write PASS'
require_marker "$boot1_log" '[btrfs-data-test] write pattern A PASS'
require_marker "$boot1_log" '[btrfs-data-test] fsync A PASS'
require_marker "$boot1_log" '[btrfs-data-test] read back A PASS'
require_marker "$boot1_log" '[btrfs-data-test] stage B at commit point PASS'
require_marker "$boot1_log" '[btrfs-data-test] old data survives before apply PASS'
if fatal_seen "$boot1_log"; then
  echo "[btrfs-data-test] FAIL: fatal exception during boot 1" >&2
  exit 1
fi

echo "[btrfs-data-test] Verifying the on-disk state after the crash point"
python3 "$fixture_generator" --verify-journal "$fixture_path" \
  --expect-journal committed >/dev/null
python3 "$fixture_generator" --verify-data "$fixture_path" \
  --data-name s3data.bin --data-pattern a >/dev/null

boot2_log="$log_dir/boot2.log"
echo "[btrfs-data-test] Boot 2: replay, append, truncate, large files, staged crash"
run_boot "$boot2_log"
wait_for_marker "$boot2_log" '[btrfs-data-test] CRASH_BETWEEN_CHUNKS' \
  "$timeout_seconds" 'the multi-chunk crash point'
stop_qemu

require_marker "$boot2_log" '[btrfs] journal: replaying committed transaction'
require_marker "$boot2_log" '[btrfs] journal replay: applied'
require_marker "$boot2_log" '[btrfs-data-test] replay after crash PASS'
require_marker "$boot2_log" '[btrfs-data-test] append PASS'
require_marker "$boot2_log" '[btrfs-data-test] fsync append PASS'
require_marker "$boot2_log" '[btrfs-data-test] append read back PASS'
require_marker "$boot2_log" '[btrfs-data-test] truncate PASS'
require_marker "$boot2_log" '[btrfs-data-test] fsync truncate PASS'
require_marker "$boot2_log" '[btrfs-data-test] truncate read back PASS'
require_marker "$boot2_log" '[btrfs-data-test] remount PASS'
require_marker "$boot2_log" '[btrfs-data-test] state after remount PASS'
require_marker "$boot2_log" '[btrfs-data-test] large file write PASS'
require_marker "$boot2_log" '[btrfs-data-test] large file read back PASS'
require_marker "$boot2_log" '[btrfs-data-test] large offset overwrite PASS'
require_marker "$boot2_log" '[btrfs-data-test] large overwrite read back PASS'
require_marker "$boot2_log" '[btrfs-data-test] large truncate PASS'
require_marker "$boot2_log" '[btrfs-data-test] large truncate read back PASS'
require_marker "$boot2_log" '[btrfs-data-test] large append PASS'
require_marker "$boot2_log" '[btrfs-data-test] large final read back PASS'
require_marker "$boot2_log" '[btrfs-data-test] huge file write PASS'
require_marker "$boot2_log" '[btrfs-data-test] huge file read back PASS'
require_marker "$boot2_log" '[btrfs-data-test] huge truncate PASS'
require_marker "$boot2_log" '[btrfs-data-test] huge truncate read back PASS'
require_marker "$boot2_log" '[btrfs-data-test] huge unlink PASS'
require_marker "$boot2_log" '[btrfs-data-test] huge unlink verified PASS'
require_marker "$boot2_log" '[btrfs-data-test] mega file write PASS'
require_marker "$boot2_log" '[btrfs-data-test] mega file read back PASS'
require_marker "$boot2_log" '[btrfs-data-test] originals intact PASS'
require_marker "$boot2_log" '[btrfs-data-test] create marker PASS'
require_marker "$boot2_log" '[btrfs-data-test] staged prefix write PASS'
require_marker "$boot2_log" '[btrfs-data-test] staged prefix read back PASS'
require_marker "$boot2_log" '[btrfs-data-test] stage last chunk PASS'
if fatal_seen "$boot2_log"; then
  echo "[btrfs-data-test] FAIL: fatal exception during boot 2" >&2
  exit 1
fi

echo "[btrfs-data-test] Verifying the on-disk data after boot 2"
python3 "$fixture_generator" --verify-journal "$fixture_path" \
  --expect-journal committed >/dev/null
python3 "$fixture_generator" --verify-data "$fixture_path" \
  --data-name s3data.bin --data-pattern final >/dev/null
python3 "$fixture_generator" --verify-data "$fixture_path" \
  --data-name s3large.bin --data-pattern large >/dev/null
python3 "$fixture_generator" --verify-data "$fixture_path" \
  --data-name s3mega.bin --data-pattern mega >/dev/null
python3 "$fixture_generator" --verify-data "$fixture_path" \
  --data-name s3staged.bin --data-pattern stagedprefix >/dev/null
python3 "$fixture_generator" --absent-data "$fixture_path" \
  --data-name s3huge.bin >/dev/null
python3 "$fixture_generator" --verify-alloc "$fixture_path" \
  --require-commit >/dev/null
bash "$repo_root/scripts/shell/btrfs-fsck.sh" "$fixture_path" >/dev/null

boot3_log="$log_dir/boot3.log"
echo "[btrfs-data-test] Boot 3: replay the staged chunk and verify"
run_boot "$boot3_log"
wait_for_marker "$boot3_log" '[btrfs-data-test] PASS' \
  "$timeout_seconds" 'the staged-chunk replay phase'
stop_qemu

require_marker "$boot3_log" '[btrfs] journal: replaying committed transaction'
require_marker "$boot3_log" '[btrfs] journal replay: applied'
require_marker "$boot3_log" '[btrfs-data-test] staged replay read back PASS'
require_marker "$boot3_log" '[btrfs-data-test] large after replay PASS'
require_marker "$boot3_log" '[btrfs-data-test] mega after replay PASS'
require_marker "$boot3_log" '[btrfs-data-test] marker present PASS'
require_marker "$boot3_log" '[btrfs-data-test] originals intact PASS'
require_marker "$boot3_log" '[btrfs-data-test] create final marker PASS'
require_marker "$boot3_log" '[btrfs-data-test] PASS'
if fatal_seen "$boot3_log"; then
  echo "[btrfs-data-test] FAIL: fatal exception during boot 3" >&2
  exit 1
fi

echo "[btrfs-data-test] Verifying the on-disk data after boot 3"
python3 "$fixture_generator" --verify-journal "$fixture_path" \
  --expect-journal applied >/dev/null
python3 "$fixture_generator" --verify-data "$fixture_path" \
  --data-name s3staged.bin --data-pattern staged >/dev/null
python3 "$fixture_generator" --verify-data "$fixture_path" \
  --data-name s3large.bin --data-pattern large >/dev/null
python3 "$fixture_generator" --verify-data "$fixture_path" \
  --data-name s3mega.bin --data-pattern mega >/dev/null
bash "$repo_root/scripts/shell/btrfs-fsck.sh" "$fixture_path" >/dev/null

boot4_log="$log_dir/boot4.log"
echo "[btrfs-data-test] Boot 4: final data after a cold boot"
run_boot "$boot4_log"
wait_for_marker "$boot4_log" '[btrfs-data-test] PASS' \
  "$timeout_seconds" 'the final cold-boot check'
stop_qemu

require_marker "$boot4_log" '[btrfs-data-test] final content after cold boot PASS'
require_marker "$boot4_log" '[btrfs-data-test] large final after cold boot PASS'
require_marker "$boot4_log" '[btrfs-data-test] staged final after cold boot PASS'
require_marker "$boot4_log" '[btrfs-data-test] huge file removed PASS'
require_marker "$boot4_log" '[btrfs-data-test] mega final after cold boot PASS'
require_marker "$boot4_log" '[btrfs-data-test] marker present PASS'
require_marker "$boot4_log" '[btrfs-data-test] final marker present PASS'
require_marker "$boot4_log" '[btrfs-data-test] originals intact PASS'
require_marker "$boot4_log" '[btrfs-data-test] PASS'
if fatal_seen "$boot4_log"; then
  echo "[btrfs-data-test] FAIL: fatal exception during boot 4" >&2
  exit 1
fi

if grep -Eiq '\[btrfs-data-test\] .*FAIL' \
    "$boot1_log" "$boot2_log" "$boot3_log" "$boot4_log"; then
  echo "[btrfs-data-test] FAIL: a self-test marker reported failure" >&2
  grep -E '\[btrfs-data-test\] .*FAIL' \
    "$boot1_log" "$boot2_log" "$boot3_log" "$boot4_log" >&2 || true
  exit 1
fi

python3 "$fixture_generator" --verify-data "$fixture_path" \
  --data-name s3data.bin --data-pattern final >/dev/null
python3 "$fixture_generator" --verify-data "$fixture_path" \
  --data-name s3mega.bin --data-pattern mega >/dev/null
bash "$repo_root/scripts/shell/btrfs-fsck.sh" "$fixture_path" >/dev/null

echo "[btrfs-data-test] PASS: write, fsync ordering, crash replay, range writes, truncate, and reboot persistence verified"
