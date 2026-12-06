#!/usr/bin/env bash
# S1 Btrfs journal test.
#
# Builds a disposable real-format fixture with two unreferenced scratch blocks
# (pattern A). Boot 1 commits a two-entry journal and stops exactly at the
# commit point; the host kills QEMU and confirms the scratch blocks are still A.
# Boot 2 must replay the committed transaction before mounting (scratch becomes
# B), then a normal commit (C) and an abort (D, discarded) must behave. Boot 3
# tears the newest header checksum and must fall back to the previous commit.
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
build_dir="${BUILD_DIR:-build/btrfs-trans-test}"
if [[ "$build_dir" != /* ]]; then build_dir="$repo_root/$build_dir"; fi
img_path="${OS_IMG:-$build_dir/os.img}"
if [[ "$img_path" != /* ]]; then img_path="$repo_root/$img_path"; fi
fixture_dir="$build_dir/fixtures"
log_dir="$build_dir/log"
fixture_path="$fixture_dir/journal.img"
qemu_cmd="${QEMU:-qemu-system-x86_64}"
timeout_seconds="${BTRFS_TRANS_TEST_TIMEOUT_SECONDS:-120}"
memory_size="${SMOKE_MEMORY:-128M}"
fixture_size_mb="${BTRFS_FIXTURE_MB:-32}"
fixture_generator="$repo_root/scripts/python/create-btrfs-fixture.py"
qemu_pid=""

if [[ ! "$timeout_seconds" =~ ^[1-9][0-9]*$ ]]; then
  echo "[btrfs-trans-test] Invalid BTRFS_TRANS_TEST_TIMEOUT_SECONDS: $timeout_seconds" >&2
  exit 2
fi
if [[ ! -f "$img_path" ]]; then
  echo "[btrfs-trans-test] OS image not found: $img_path" >&2
  exit 2
fi
if [[ ! -x "$qemu_cmd" ]] && ! command -v "$qemu_cmd" >/dev/null 2>&1; then
  echo "[btrfs-trans-test] QEMU executable not found: $qemu_cmd" >&2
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
    echo "[btrfs-trans-test] FAIL: missing marker '$marker' in $log" >&2
    echo "--- last 100 lines ---" >&2
    tail -n 100 "$log" >&2 || true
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
      echo "[btrfs-trans-test] FAIL: panic or fatal exception while waiting for $description" >&2
      tail -n 120 "$log" >&2 || true
      return 1
    fi
    if ! kill -0 "$qemu_pid" 2>/dev/null; then
      echo "[btrfs-trans-test] FAIL: QEMU exited while waiting for $description" >&2
      tail -n 120 "$log" >&2 || true
      return 1
    fi
    sleep 0.25
  done
  echo "[btrfs-trans-test] FAIL: timed out waiting for $description" >&2
  tail -n 120 "$log" >&2 || true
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

echo "[btrfs-trans-test] Creating journal fixture"
python3 "$fixture_generator" --output "$fixture_path" \
  --size-mb "$fixture_size_mb" --label NOVATBTRFSJRNL --variant journal
python3 "$fixture_generator" --verify "$fixture_path" --verify-variant journal >/dev/null

: > "$log_dir/qemu.log"
{
  echo "Profile: q35, AHCI, TCG, qemu64, $memory_size RAM, S1 journal fixture"
  "$qemu_cmd" --version | head -n 1
} > "$log_dir/versions.log"

boot1_log="$log_dir/boot1.log"
echo "[btrfs-trans-test] Boot 1: commit journal, stop before apply"
run_boot "$boot1_log"
wait_for_marker "$boot1_log" '[btrfs-trans-test] CRASH_AFTER_COMMIT' \
  "$timeout_seconds" 'the commit-point marker'
stop_qemu

require_marker "$boot1_log" '[btrfs] Mounted label="NOVATBTRFSJRNL"'
require_marker "$boot1_log" '[btrfs] journal: committed sequence=1 entries=2'
require_marker "$boot1_log" '[btrfs-trans-test] initial state PASS'
require_marker "$boot1_log" '[btrfs-trans-test] commit point PASS'
if fatal_seen "$boot1_log"; then
  echo "[btrfs-trans-test] FAIL: fatal exception during boot 1" >&2
  exit 1
fi
if ! python3 "$fixture_generator" --verify-scratch "$fixture_path" --expect-pattern a; then
  echo "[btrfs-trans-test] FAIL: entries were applied before the crash" >&2
  exit 1
fi

boot2_log="$log_dir/boot2.log"
echo "[btrfs-trans-test] Boot 2: replay committed journal, then commit/abort"
run_boot "$boot2_log"
wait_for_marker "$boot2_log" '[btrfs-trans-test] PASS' \
  "$timeout_seconds" 'the journal self-test'
stop_qemu

require_marker "$boot2_log" '[btrfs] journal: replaying committed transaction'
require_marker "$boot2_log" '[btrfs] journal replay: applied 2 entries'
require_marker "$boot2_log" '[btrfs-trans-test] mount PASS'
require_marker "$boot2_log" '[btrfs-trans-test] replay after crash PASS'
require_marker "$boot2_log" '[btrfs-trans-test] commit PASS'
require_marker "$boot2_log" '[btrfs-trans-test] abort PASS'
require_marker "$boot2_log" '[btrfs-trans-test] PASS'
if fatal_seen "$boot2_log"; then
  echo "[btrfs-trans-test] FAIL: fatal exception during boot 2" >&2
  exit 1
fi
if grep -Eiq '\[btrfs-trans-test\] .*FAIL' "$boot1_log" "$boot2_log"; then
  echo "[btrfs-trans-test] FAIL: a self-test marker reported failure" >&2
  grep -E '\[btrfs-trans-test\] .*FAIL' "$boot1_log" "$boot2_log" >&2 || true
  exit 1
fi

python3 "$fixture_generator" --verify-scratch "$fixture_path" --expect-pattern c \
  >/dev/null
python3 "$fixture_generator" --verify-journal "$fixture_path" --expect-journal applied \
  >/dev/null

boot3_log="$log_dir/boot3.log"
echo "[btrfs-trans-test] Boot 3: torn newest header, recover from previous commit"
python3 "$fixture_generator" --torn-journal "$fixture_path" >/dev/null
run_boot "$boot3_log"
wait_for_marker "$boot3_log" '[btrfs-trans-test] PASS' \
  "$timeout_seconds" 'the torn-header recovery test'
stop_qemu

require_marker "$boot3_log" '[btrfs] journal: newest header is torn, using the previous commit'
require_marker "$boot3_log" '[btrfs] journal replay: applied 2 entries'
require_marker "$boot3_log" '[btrfs-trans-test] PASS'
if fatal_seen "$boot3_log"; then
  echo "[btrfs-trans-test] FAIL: fatal exception during boot 3" >&2
  exit 1
fi
if grep -Eiq '\[btrfs-trans-test\] .*FAIL' "$boot3_log"; then
  echo "[btrfs-trans-test] FAIL: a self-test marker reported failure in boot 3" >&2
  grep -E '\[btrfs-trans-test\] .*FAIL' "$boot3_log" >&2 || true
  exit 1
fi
python3 "$fixture_generator" --verify-scratch "$fixture_path" --expect-pattern c \
  >/dev/null
python3 "$fixture_generator" --verify-journal "$fixture_path" --expect-journal applied \
  >/dev/null

echo "[btrfs-trans-test] PASS: journal commit, crash replay, commit, abort, and torn-header recovery verified"
