#!/usr/bin/env bash
# S4 durability / G6 storage crash test.
#
# Drives a multi-boot power-loss matrix over disposable writable Btrfs
# fixtures. The host selects a scenario/phase per boot through a control block
# in the fixture's reserved pre-journal area (0x1F000), kills QEMU at the injected interruption point,
# and independently checks the on-disk trees and checksums between boots.
#
# Scenarios:
#   1 create -> reboot -> read -> update -> reboot -> read
#   2 interrupt before the journal COMMITTED header (previous data survives)
#   3 interrupt after the COMMITTED header (next mount replays the update)
#   4 tear the newest journal header (fall back to the previous commit)
#   5 corrupt the superblock (safe rejection with diagnostics)
#   6 corrupt a file data block (checksum mismatch, filesystem still usable)
#   7 corrupt a metadata tree block (safe rejection with diagnostics)
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
build_dir="${BUILD_DIR:-build/storage-crash-test}"
if [[ "$build_dir" != /* ]]; then build_dir="$repo_root/$build_dir"; fi
img_path="${OS_IMG:-$build_dir/os.img}"
if [[ "$img_path" != /* ]]; then img_path="$repo_root/$img_path"; fi
fixture_dir="$build_dir/fixtures"
log_dir="$build_dir/log"
qemu_cmd="${QEMU:-qemu-system-x86_64}"
timeout_seconds="${STORAGE_CRASH_TEST_TIMEOUT_SECONDS:-150}"
memory_size="${SMOKE_MEMORY:-128M}"
fixture_size_mb="${BTRFS_FIXTURE_MB:-32}"
fixture_generator="$repo_root/scripts/python/create-btrfs-fixture.py"
qemu_pid=""
all_logs=()

if [[ ! "$timeout_seconds" =~ ^[1-9][0-9]*$ ]]; then
  echo "[storage-crash-test] Invalid STORAGE_CRASH_TEST_TIMEOUT_SECONDS: $timeout_seconds" >&2
  exit 2
fi
if [[ ! -f "$img_path" ]]; then
  echo "[storage-crash-test] OS image not found: $img_path" >&2
  exit 2
fi
if [[ ! -x "$qemu_cmd" ]] && ! command -v "$qemu_cmd" >/dev/null 2>&1; then
  echo "[storage-crash-test] QEMU executable not found: $qemu_cmd" >&2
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
    echo "[storage-crash-test] FAIL: missing marker '$marker' in $log" >&2
    echo "--- last 120 lines ---" >&2
    tail -n 120 "$log" >&2 || true
    return 1
  fi
}

refute_marker() {
  local log="$1" marker="$2"
  if grep -qF -- "$marker" "$log"; then
    echo "[storage-crash-test] FAIL: unexpected marker '$marker' in $log" >&2
    tail -n 120 "$log" >&2 || true
    return 1
  fi
}

require_regex() {
  local log="$1" pattern="$2" description="$3"
  if ! grep -Eq -- "$pattern" "$log"; then
    echo "[storage-crash-test] FAIL: missing $description in $log" >&2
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
      echo "[storage-crash-test] FAIL: panic or fatal exception while waiting for $description" >&2
      tail -n 140 "$log" >&2 || true
      return 1
    fi
    if ! kill -0 "$qemu_pid" 2>/dev/null; then
      echo "[storage-crash-test] FAIL: QEMU exited while waiting for $description" >&2
      tail -n 140 "$log" >&2 || true
      return 1
    fi
    sleep 0.25
  done
  echo "[storage-crash-test] FAIL: timed out waiting for $description" >&2
  tail -n 140 "$log" >&2 || true
  return 1
}

run_boot() {
  local fixture="$1" serial_log="$2"
  : > "$serial_log"
  "$qemu_cmd" \
    -machine q35 \
    -accel tcg \
    -cpu qemu64 \
    -drive "if=ide,index=0,media=disk,format=raw,file=$img_path" \
    -drive "if=ide,index=1,media=disk,format=raw,file=$fixture" \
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

make_fixture() {
  local fixture="$1" variant="$2"
  python3 "$fixture_generator" --output "$fixture" \
    --size-mb "$fixture_size_mb" --label NOVATBTRFSCRASH --variant "$variant"
  python3 "$fixture_generator" --verify "$fixture" \
    --verify-variant "$variant" >/dev/null
}

set_control() {
  local fixture="$1" scenario="$2" phase="$3"
  python3 "$fixture_generator" --control "$fixture" \
    --scenario "$scenario" --phase "$phase" >/dev/null
}

boot_wait() {
  local fixture="$1" scenario="$2" phase="$3" log="$4" marker="$5"
  local description="$6"
  all_logs+=("$log")
  set_control "$fixture" "$scenario" "$phase"
  run_boot "$fixture" "$log"
  wait_for_marker "$log" "$marker" "$timeout_seconds" "$description"
  stop_qemu
}

verify_data() {
  local fixture="$1" pattern="$2"
  python3 "$fixture_generator" --verify-data "$fixture" \
    --data-name s4data.bin --data-pattern "$pattern" >/dev/null
}

check_no_selftest_failure() {
  local log="$1"
  if grep -Eiq '\[btrfs-storage-crash-test\] .*FAIL' "$log"; then
    echo "[storage-crash-test] FAIL: self-test reported failure in $log" >&2
    grep -E '\[btrfs-storage-crash-test\] .*FAIL' "$log" >&2 || true
    exit 1
  fi
}

check_no_fatal() {
  local log="$1" description="$2"
  if fatal_seen "$log"; then
    echo "[storage-crash-test] FAIL: fatal exception during $description" >&2
    exit 1
  fi
}

: > "$log_dir/qemu.log"
{
  echo "Profile: q35, AHCI, TCG, qemu64, $memory_size RAM, S4 crash matrix"
  "$qemu_cmd" --version | head -n 1
} > "$log_dir/versions.log"

# --- Scenario 1: create, reboot, read, update, reboot, read ----------------
cycle_img="$fixture_dir/cycle.img"
echo "[storage-crash-test] Scenario 1: create/read/update/reboot cycle"
make_fixture "$cycle_img" mutable

log="$log_dir/cycle-boot1.log"
boot_wait "$cycle_img" 1 1 "$log" '[btrfs-storage-crash-test] PASS' \
  'the cycle create phase'
require_marker "$log" '[btrfs-storage-crash-test] create A PASS'
require_marker "$log" '[btrfs-storage-crash-test] fsync A PASS'
require_marker "$log" '[btrfs-storage-crash-test] read back A PASS'
require_marker "$log" '[btrfs-storage-crash-test] originals intact PASS'
check_no_fatal "$log" 'cycle boot 1'
check_no_selftest_failure "$log"
verify_data "$cycle_img" s4a
bash "$repo_root/scripts/shell/btrfs-fsck.sh" "$cycle_img" >/dev/null

log="$log_dir/cycle-boot2.log"
boot_wait "$cycle_img" 1 2 "$log" '[btrfs-storage-crash-test] PASS' \
  'the cycle read/update phase'
require_marker "$log" '[btrfs-storage-crash-test] create survived reboot PASS'
require_marker "$log" '[btrfs-storage-crash-test] update B PASS'
require_marker "$log" '[btrfs-storage-crash-test] fsync B PASS'
require_marker "$log" '[btrfs-storage-crash-test] read back B PASS'
require_marker "$log" '[btrfs-storage-crash-test] originals intact PASS'
check_no_fatal "$log" 'cycle boot 2'
check_no_selftest_failure "$log"
verify_data "$cycle_img" s4b
python3 "$fixture_generator" --verify-alloc "$cycle_img" \
  --min-generation 2 --require-commit >/dev/null
bash "$repo_root/scripts/shell/btrfs-fsck.sh" "$cycle_img" >/dev/null

log="$log_dir/cycle-boot3.log"
boot_wait "$cycle_img" 1 3 "$log" '[btrfs-storage-crash-test] PASS' \
  'the cycle cold-boot phase'
require_marker "$log" '[btrfs-storage-crash-test] update survived reboot PASS'
require_marker "$log" '[btrfs-storage-crash-test] originals intact PASS'
check_no_fatal "$log" 'cycle boot 3'
check_no_selftest_failure "$log"
verify_data "$cycle_img" s4b
bash "$repo_root/scripts/shell/btrfs-fsck.sh" "$cycle_img" >/dev/null

# --- Scenario 2: interrupt before the journal commit point -----------------
before_img="$fixture_dir/crash-before.img"
echo "[storage-crash-test] Scenario 2: interrupt before the commit point"
make_fixture "$before_img" mutable

log="$log_dir/crash-before-boot1.log"
boot_wait "$before_img" 2 1 "$log" \
  '[btrfs-storage-crash-test] CRASH_BEFORE_COMMIT' \
  'the pre-commit interruption'
require_marker "$log" '[btrfs-storage-crash-test] create A PASS'
require_marker "$log" '[btrfs-storage-crash-test] read back A PASS'
check_no_fatal "$log" 'crash-before boot 1'
verify_data "$before_img" s4a
python3 "$fixture_generator" --verify-journal "$before_img" \
  --expect-journal applied >/dev/null

log="$log_dir/crash-before-boot2.log"
boot_wait "$before_img" 2 2 "$log" '[btrfs-storage-crash-test] PASS' \
  'the pre-commit recovery'
require_marker "$log" '[btrfs-storage-crash-test] previous data survived PASS'
require_marker "$log" '[btrfs-storage-crash-test] originals intact PASS'
refute_marker "$log" '[btrfs] journal: replaying committed transaction'
check_no_fatal "$log" 'crash-before boot 2'
check_no_selftest_failure "$log"
verify_data "$before_img" s4a

# --- Scenario 3: interrupt after the journal commit point ------------------
after_img="$fixture_dir/crash-after.img"
echo "[storage-crash-test] Scenario 3: interrupt after the commit point"
make_fixture "$after_img" mutable

log="$log_dir/crash-after-boot1.log"
boot_wait "$after_img" 3 1 "$log" \
  '[btrfs-storage-crash-test] CRASH_AFTER_COMMIT' \
  'the post-commit interruption'
require_marker "$log" '[btrfs-storage-crash-test] create A PASS'
require_marker "$log" '[btrfs-storage-crash-test] stage B at commit point PASS'
check_no_fatal "$log" 'crash-after boot 1'
verify_data "$after_img" s4a
python3 "$fixture_generator" --verify-journal "$after_img" \
  --expect-journal committed >/dev/null

log="$log_dir/crash-after-boot2.log"
boot_wait "$after_img" 3 2 "$log" '[btrfs-storage-crash-test] PASS' \
  'the post-commit replay'
require_marker "$log" '[btrfs] journal: replaying committed transaction'
require_marker "$log" '[btrfs] journal replay: applied'
require_marker "$log" '[btrfs-storage-crash-test] committed update replayed PASS'
require_marker "$log" '[btrfs-storage-crash-test] originals intact PASS'
check_no_fatal "$log" 'crash-after boot 2'
check_no_selftest_failure "$log"
verify_data "$after_img" s4b
python3 "$fixture_generator" --verify-journal "$after_img" \
  --expect-journal applied >/dev/null
bash "$repo_root/scripts/shell/btrfs-fsck.sh" "$after_img" >/dev/null

# --- Scenario 4: torn newest journal header --------------------------------
torn_img="$fixture_dir/torn-header.img"
echo "[storage-crash-test] Scenario 4: torn newest journal header"
make_fixture "$torn_img" mutable

log="$log_dir/torn-header-boot1.log"
boot_wait "$torn_img" 4 1 "$log" \
  '[btrfs-storage-crash-test] CRASH_AFTER_COMMIT' \
  'the staged torn-header transaction'
require_marker "$log" '[btrfs-storage-crash-test] stage B at commit point PASS'
check_no_fatal "$log" 'torn-header boot 1'
verify_data "$torn_img" s4a
python3 "$fixture_generator" --torn-journal "$torn_img" >/dev/null

log="$log_dir/torn-header-boot2.log"
boot_wait "$torn_img" 4 2 "$log" '[btrfs-storage-crash-test] PASS' \
  'the torn-header fallback'
require_marker "$log" '[btrfs] journal: newest header is torn, using the previous commit'
require_marker "$log" '[btrfs-storage-crash-test] previous data survived PASS'
require_marker "$log" '[btrfs-storage-crash-test] originals intact PASS'
check_no_fatal "$log" 'torn-header boot 2'
check_no_selftest_failure "$log"
verify_data "$torn_img" s4a
bash "$repo_root/scripts/shell/btrfs-fsck.sh" "$torn_img" >/dev/null

# --- Scenario 5: corrupt superblock ----------------------------------------
super_img="$fixture_dir/bad-superblock.img"
echo "[storage-crash-test] Scenario 5: corrupt superblock rejection"
make_fixture "$super_img" bad-super

log="$log_dir/bad-superblock-boot1.log"
boot_wait "$super_img" 5 1 "$log" '[btrfs-storage-crash-test] PASS' \
  'the corrupt-superblock rejection'
require_marker "$log" '[btrfs] Superblock checksum mismatch'
require_marker "$log" '[btrfs] Superblock validation failed'
require_marker "$log" '[btrfs-storage-crash-test] corrupt superblock rejected PASS'
require_marker "$log" '[btrfs-storage-crash-test] filesystem not mounted PASS'
check_no_fatal "$log" 'bad-superblock boot'
check_no_selftest_failure "$log"

# --- Scenario 6: corrupt file data -----------------------------------------
data_img="$fixture_dir/bad-data.img"
echo "[storage-crash-test] Scenario 6: corrupt data block detection"
make_fixture "$data_img" mutable

log="$log_dir/bad-data-boot1.log"
boot_wait "$data_img" 6 1 "$log" \
  '[btrfs-storage-crash-test] READY_FOR_CORRUPTION' \
  'the data-write phase'
require_marker "$log" '[btrfs-storage-crash-test] create A PASS'
require_marker "$log" '[btrfs-storage-crash-test] read back A PASS'
check_no_fatal "$log" 'bad-data boot 1'
verify_data "$data_img" s4a
bash "$repo_root/scripts/shell/btrfs-fsck.sh" "$data_img" >/dev/null

python3 "$fixture_generator" --corrupt-data "$data_img" \
  --data-name s4data.bin >/dev/null
if python3 "$fixture_generator" --verify-data "$data_img" \
    --data-name s4data.bin --data-pattern s4a >/dev/null 2>&1; then
  echo "[storage-crash-test] FAIL: data corruption was not applied" >&2
  exit 1
fi

log="$log_dir/bad-data-boot2.log"
boot_wait "$data_img" 6 2 "$log" '[btrfs-storage-crash-test] PASS' \
  'the corrupted-data read'
require_marker "$log" '[btrfs] Data checksum mismatch'
require_marker "$log" '[btrfs-storage-crash-test] mount after data corruption PASS'
require_marker "$log" '[btrfs-storage-crash-test] data checksum rejection PASS'
require_marker "$log" '[btrfs-storage-crash-test] unrelated file still readable PASS'
check_no_fatal "$log" 'bad-data boot 2'
check_no_selftest_failure "$log"

# --- Scenario 7: corrupt metadata tree -------------------------------------
tree_img="$fixture_dir/bad-tree.img"
echo "[storage-crash-test] Scenario 7: corrupt metadata tree rejection"
make_fixture "$tree_img" mutable
python3 "$fixture_generator" --corrupt-block "$tree_img" \
  --block-offset 0x202000 >/dev/null

log="$log_dir/bad-tree-boot1.log"
boot_wait "$tree_img" 7 1 "$log" '[btrfs-storage-crash-test] PASS' \
  'the corrupt-tree rejection'
require_regex "$log" '\[btrfs\] (Node checksum mismatch|Checksum tree root is corrupt)' \
  'a metadata corruption diagnostic'
require_marker "$log" '[btrfs-storage-crash-test] corrupt tree rejected PASS'
require_marker "$log" '[btrfs-storage-crash-test] filesystem not mounted PASS'
check_no_fatal "$log" 'bad-tree boot'
check_no_selftest_failure "$log"

# --- Scenario 8: unlink/create under ENOSPC --------------------------------
enospc_img="$fixture_dir/enospc-unlink.img"
echo "[storage-crash-test] Scenario 8: unlink and create under ENOSPC"
make_fixture "$enospc_img" mutable
python3 "$fixture_generator" --exhaust-allocator "$enospc_img" >/dev/null

log="$log_dir/enospc-boot1.log"
boot_wait "$enospc_img" 8 1 "$log" '[btrfs-storage-crash-test] PASS' \
  'the ENOSPC unlink/create phase'
require_marker "$log" '[btrfs-storage-crash-test] mount with exhausted allocator PASS'
require_marker "$log" '[btrfs-storage-crash-test] unlink under ENOSPC rejected PASS'
require_marker "$log" '[btrfs-storage-crash-test] hello survives rejected unlink PASS'
require_marker "$log" '[btrfs-storage-crash-test] create under ENOSPC rejected PASS'
require_marker "$log" '[btrfs-storage-crash-test] rejected create leaves tree intact PASS'
check_no_fatal "$log" 'enospc boot 1'
check_no_selftest_failure "$log"
bash "$repo_root/scripts/shell/btrfs-fsck.sh" "$enospc_img" >/dev/null

log="$log_dir/enospc-boot2.log"
boot_wait "$enospc_img" 8 2 "$log" '[btrfs-storage-crash-test] PASS' \
  'the ENOSPC cold-boot check'
require_marker "$log" '[btrfs-storage-crash-test] originals intact PASS'
check_no_fatal "$log" 'enospc boot 2'
check_no_selftest_failure "$log"
bash "$repo_root/scripts/shell/btrfs-fsck.sh" "$enospc_img" >/dev/null

# --- Scenario 9: truncate during allocator exhaustion (OOM) ----------------
trunc_img="$fixture_dir/truncate-oom.img"
echo "[storage-crash-test] Scenario 9: truncate under OOM remains consistent"
make_fixture "$trunc_img" mutable

log="$log_dir/truncate-oom-boot1.log"
boot_wait "$trunc_img" 9 1 "$log" '[btrfs-storage-crash-test] PASS' \
  'the truncate OOM setup phase'
require_marker "$log" '[btrfs-storage-crash-test] create A PASS'
require_marker "$log" '[btrfs-storage-crash-test] read back A PASS'
check_no_fatal "$log" 'truncate-oom boot 1'
check_no_selftest_failure "$log"
verify_data "$trunc_img" s4a
python3 "$fixture_generator" --exhaust-allocator "$trunc_img" >/dev/null

log="$log_dir/truncate-oom-boot2.log"
boot_wait "$trunc_img" 9 2 "$log" '[btrfs-storage-crash-test] PASS' \
  'the truncate-under-OOM rejection'
require_marker "$log" '[btrfs-storage-crash-test] truncate under OOM rejected PASS'
require_marker "$log" '[btrfs-storage-crash-test] data intact after rejected truncate PASS'
require_marker "$log" '[btrfs-storage-crash-test] originals intact PASS'
check_no_fatal "$log" 'truncate-oom boot 2'
check_no_selftest_failure "$log"
verify_data "$trunc_img" s4a
bash "$repo_root/scripts/shell/btrfs-fsck.sh" "$trunc_img" >/dev/null

log="$log_dir/truncate-oom-boot3.log"
boot_wait "$trunc_img" 9 3 "$log" '[btrfs-storage-crash-test] PASS' \
  'the truncate-under-OOM cold-boot check'
require_marker "$log" '[btrfs-storage-crash-test] data intact after reboot PASS'
require_marker "$log" '[btrfs-storage-crash-test] originals intact PASS'
check_no_fatal "$log" 'truncate-oom boot 3'
check_no_selftest_failure "$log"
verify_data "$trunc_img" s4a
bash "$repo_root/scripts/shell/btrfs-fsck.sh" "$trunc_img" >/dev/null

# --- Scenarios 10-12: multi-chunk write interrupted at each chunk ----------
for chunk in 1 2 3; do
  scenario=$((9 + chunk))
  pattern="s4c${chunk}"
  multi_img="$fixture_dir/multi-chunk-${chunk}.img"
  echo "[storage-crash-test] Scenario $scenario: multi-chunk write interrupted at chunk $chunk"
  make_fixture "$multi_img" mutable

  log="$log_dir/multi-chunk-${chunk}-boot1.log"
  boot_wait "$multi_img" "$scenario" 1 "$log" \
    '[btrfs-storage-crash-test] CRASH_AFTER_CHUNK' \
    "the chunk $chunk commit-point interruption"
  require_marker "$log" '[btrfs-storage-crash-test] create multi-chunk file PASS'
  require_marker "$log" '[btrfs-storage-crash-test] multi-chunk crash point staged PASS'
  check_no_fatal "$log" "multi-chunk $chunk boot 1"
  check_no_selftest_failure "$log"
  python3 "$fixture_generator" --verify-journal "$multi_img" \
    --expect-journal committed >/dev/null

  log="$log_dir/multi-chunk-${chunk}-boot2.log"
  boot_wait "$multi_img" "$scenario" 2 "$log" \
    '[btrfs-storage-crash-test] PASS' \
    "the chunk $chunk replay"
  require_marker "$log" '[btrfs] journal replay: applied'
  require_marker "$log" '[btrfs-storage-crash-test] multi-chunk content matches committed prefix PASS'
  require_marker "$log" '[btrfs-storage-crash-test] originals intact PASS'
  check_no_fatal "$log" "multi-chunk $chunk boot 2"
  check_no_selftest_failure "$log"
  python3 "$fixture_generator" --verify-journal "$multi_img" \
    --expect-journal applied >/dev/null
  python3 "$fixture_generator" --verify-data "$multi_img" \
    --data-name s4data.bin --data-pattern "$pattern" >/dev/null
  bash "$repo_root/scripts/shell/btrfs-fsck.sh" "$multi_img" >/dev/null

  log="$log_dir/multi-chunk-${chunk}-boot3.log"
  boot_wait "$multi_img" "$scenario" 3 "$log" \
    '[btrfs-storage-crash-test] PASS' \
    "the chunk $chunk cold-boot check"
  require_marker "$log" '[btrfs-storage-crash-test] multi-chunk content matches committed prefix PASS'
  require_marker "$log" '[btrfs-storage-crash-test] originals intact PASS'
  check_no_fatal "$log" "multi-chunk $chunk boot 3"
  check_no_selftest_failure "$log"
  python3 "$fixture_generator" --verify-data "$multi_img" \
    --data-name s4data.bin --data-pattern "$pattern" >/dev/null
  bash "$repo_root/scripts/shell/btrfs-fsck.sh" "$multi_img" >/dev/null
done

for log in "${all_logs[@]}"; do
  check_no_selftest_failure "$log"
done

echo "[storage-crash-test] PASS: create/update/reboot, pre-commit interruption, post-commit replay, torn-header fallback, superblock/data/tree corruption rejection, ENOSPC unlink/create, truncate-under-OOM consistency, and per-chunk multi-chunk replay verified"
