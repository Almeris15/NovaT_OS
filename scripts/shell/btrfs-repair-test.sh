#!/usr/bin/env bash
# Host-side Btrfs conservative-repair gate (F3).
#
# Proves the repair mode of btrfs-fsck:
#   * one structurally valid metadata block with a bad checksum is repaired
#     only after the full repaired copy passes data/tree/allocator verification;
#   * a bad superblock, bad file data, a structural tree failure, or more than
#     one damaged metadata block is refused with the image byte-identical;
#   * clean images are left unchanged;
#   * mutable NVTALLOC images take the allocator/extent-tree verification path.
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
build_dir="${BUILD_DIR:-build/btrfs-repair-test}"
if [[ "$build_dir" != /* ]]; then build_dir="$repo_root/$build_dir"; fi
fixture_generator="$repo_root/scripts/python/create-btrfs-fixture.py"
fsck_script="$repo_root/scripts/shell/btrfs-fsck.sh"
log_dir="$build_dir/log"

if ! command -v python3 >/dev/null 2>&1; then
  echo "[btrfs-repair-test] python3 is required" >&2
  exit 2
fi
mkdir -p "$build_dir" "$log_dir"

hash_file() {
  python3 - "$1" <<'PY'
import hashlib
import sys
print(hashlib.sha256(open(sys.argv[1], "rb").read()).hexdigest())
PY
}

fail() {
  echo "[btrfs-repair-test] FAIL: $*" >&2
  exit 1
}

expect_fsck_fail() {
  local image="$1" log="$2"
  if bash "$fsck_script" "$image" >"$log" 2>&1; then
    fail "btrfs-fsck unexpectedly accepted $(basename "$image")"
  fi
}

echo "[btrfs-repair-test] Case 1: repair a single metadata checksum"
good_img="$build_dir/bad-node.img"
python3 "$fixture_generator" --output "$good_img" --variant bad-node >/dev/null
expect_fsck_fail "$good_img" "$log_dir/bad-node-check.log"
before="$(hash_file "$good_img")"
python3 "$fixture_generator" --repair "$good_img" >"$log_dir/repair-node.log"
after="$(hash_file "$good_img")"
[[ "$before" != "$after" ]] || fail "repair did not change the bad-node image"
bash "$fsck_script" "$good_img" >"$log_dir/repaired-check.log"
python3 "$fixture_generator" --verify "$good_img" --verify-variant good >/dev/null
[[ "$(hash_file "$good_img")" == "$after" ]] || \
  fail "read-only fsck modified the repaired image"

echo "[btrfs-repair-test] Case 2: refuse bad data without writing"
bad_data_img="$build_dir/bad-data.img"
python3 "$fixture_generator" --output "$bad_data_img" --variant bad-data >/dev/null
before="$(hash_file "$bad_data_img")"
if python3 "$fixture_generator" --repair "$bad_data_img" \
    >"$log_dir/repair-data.log" 2>&1; then
  fail "repair accepted a data checksum mismatch"
fi
[[ "$(hash_file "$bad_data_img")" == "$before" ]] || \
  fail "refused data repair modified the image"
expect_fsck_fail "$bad_data_img" "$log_dir/bad-data-check.log"

echo "[btrfs-repair-test] Case 3: refuse a bad superblock without writing"
bad_super_img="$build_dir/bad-super.img"
python3 "$fixture_generator" --output "$bad_super_img" --variant bad-super >/dev/null
before="$(hash_file "$bad_super_img")"
if python3 "$fixture_generator" --repair "$bad_super_img" \
    >"$log_dir/repair-super.log" 2>&1; then
  fail "repair accepted a bad superblock"
fi
[[ "$(hash_file "$bad_super_img")" == "$before" ]] || \
  fail "refused superblock repair modified the image"
expect_fsck_fail "$bad_super_img" "$log_dir/bad-super-check.log"

echo "[btrfs-repair-test] Case 4: refuse multiple damaged metadata blocks"
double_img="$build_dir/double-node.img"
python3 "$fixture_generator" --output "$double_img" --variant good >/dev/null
python3 "$fixture_generator" --corrupt-block "$double_img" \
  --block-offset 0x200000 --block-byte 2000 >/dev/null
python3 "$fixture_generator" --corrupt-block "$double_img" \
  --block-offset 0x201000 --block-byte 2000 >/dev/null
before="$(hash_file "$double_img")"
if python3 "$fixture_generator" --repair "$double_img" \
    >"$log_dir/repair-double.log" 2>&1; then
  fail "repair accepted two damaged metadata blocks"
fi
[[ "$(hash_file "$double_img")" == "$before" ]] || \
  fail "refused double-node repair modified the image"
expect_fsck_fail "$double_img" "$log_dir/double-node-check.log"

echo "[btrfs-repair-test] Case 5: refuse a structurally invalid tree block"
struct_img="$build_dir/structural.img"
python3 "$fixture_generator" --output "$struct_img" --variant good >/dev/null
python3 "$fixture_generator" --corrupt-block "$struct_img" \
  --block-offset 0x201000 --block-byte 0x60 >/dev/null
before="$(hash_file "$struct_img")"
if python3 "$fixture_generator" --repair "$struct_img" \
    >"$log_dir/repair-structural.log" 2>&1; then
  fail "repair accepted a structurally invalid tree block"
fi
[[ "$(hash_file "$struct_img")" == "$before" ]] || \
  fail "refused structural repair modified the image"
expect_fsck_fail "$struct_img" "$log_dir/structural-check.log"

echo "[btrfs-repair-test] Case 6: repair a mutable fixture and verify allocator/tree"
mutable_img="$build_dir/mutable.img"
python3 "$fixture_generator" --output "$mutable_img" --variant mutable >/dev/null
python3 "$fixture_generator" --corrupt-block "$mutable_img" \
  --block-offset 0x200000 --block-byte 2000 >/dev/null
expect_fsck_fail "$mutable_img" "$log_dir/mutable-bad-check.log"
before="$(hash_file "$mutable_img")"
python3 "$fixture_generator" --repair "$mutable_img" \
  >"$log_dir/repair-mutable.log" 2>&1
after="$(hash_file "$mutable_img")"
[[ "$before" != "$after" ]] || fail "mutable repair did not modify the image"
bash "$fsck_script" "$mutable_img" >"$log_dir/mutable-repaired-check.log"

echo "[btrfs-repair-test] Case 7: clean image is unchanged"
clean_img="$build_dir/clean.img"
python3 "$fixture_generator" --output "$clean_img" --variant good >/dev/null
before="$(hash_file "$clean_img")"
python3 "$fixture_generator" --repair "$clean_img" \
  >"$log_dir/repair-clean.log" 2>&1
[[ "$(hash_file "$clean_img")" == "$before" ]] || \
  fail "repair modified a clean image"
bash "$fsck_script" "$clean_img" >"$log_dir/clean-check.log"

echo "[btrfs-repair-test] PASS"
