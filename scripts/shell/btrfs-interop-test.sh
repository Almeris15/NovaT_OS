#!/usr/bin/env bash
# F3 Btrfs interoperability-boundary gate.
#
# NovaT does not claim general Btrfs write interoperability. This host-side
# gate proves the documented boundary with deterministic fixture checks and,
# when btrfs-progs is available (PATH or BTRFS_PROGS_DIR=/path/to/extracted-deb),
# runs the external checks directly:
#   * btrfs-progs recognizes the NovaT fixture superblock and checksum;
#   * btrfs check / dump-tree refuse the NovaT fixture cleanly and the image
#     stays byte-identical (NovaT-specific NVTALLOC/journal extensions and the
#     reduced tree set are not a general Btrfs image);
#   * NovaT's verifier refuses a standard mkfs.btrfs --mixed image cleanly
#     (different checksum type/layout) and leaves it byte-identical.
# The external branch records SKIP when btrfs-progs is absent. Set
# BTRFS_INTEROP_REQUIRE_TOOLS=1 to make that skip a failure.
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
build_dir="${BUILD_DIR:-build/btrfs-interop-test}"
if [[ "$build_dir" != /* ]]; then build_dir="$repo_root/$build_dir"; fi
fixture_generator="$repo_root/scripts/python/create-btrfs-fixture.py"
log_dir="$build_dir/log"
require_tools="${BTRFS_INTEROP_REQUIRE_TOOLS:-0}"

if ! command -v python3 >/dev/null 2>&1; then
  echo "[btrfs-interop-test] python3 is required" >&2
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
  echo "[btrfs-interop-test] FAIL: $*" >&2
  exit 1
}

echo "[btrfs-interop-test] Deterministic NovaT boundary checks"
good_img="$build_dir/good.img"
mutable_img="$build_dir/mutable.img"
python3 "$fixture_generator" --output "$good_img" --size-mb 32 \
  --variant good >/dev/null
python3 "$fixture_generator" --verify "$good_img" --verify-variant good >/dev/null
python3 "$fixture_generator" --verify-csums "$good_img" >/dev/null
python3 "$fixture_generator" --output "$mutable_img" --size-mb 32 \
  --variant mutable >/dev/null
python3 "$fixture_generator" --verify "$mutable_img" \
  --verify-variant mutable >/dev/null

# The standard superblock fields are present, while the writable extension is
# explicitly NovaT-specific (NVTALLOC version 2) and standard Btrfs trees beyond
# chunk/root/fs/checksum/extent are not created by NovaT.
python3 - "$good_img" "$mutable_img" <<'PY'
import struct
import sys

good = open(sys.argv[1], "rb").read()
mutable = open(sys.argv[2], "rb").read()
for name, raw in (("good", good), ("mutable", mutable)):
    sb = raw[0x10000:0x11000]
    assert sb[0x40:0x48] == b"_BHRfS_M", f"{name}: magic"
    assert struct.unpack_from("<Q", sb, 0x30)[0] == 0x10000, f"{name}: bytenr"
    assert struct.unpack_from("<H", sb, 0xC4)[0] == 3, f"{name}: csum type"
    assert struct.unpack_from("<Q", sb, 0x88)[0] == 1, f"{name}: devices"
    assert struct.unpack_from("<Q", sb, 0x70)[0] == 32 * 1024 * 1024, \
        f"{name}: total_bytes"
assert good[0x230000:0x230008] != b"NVTALLOC"
assert mutable[0x230000:0x230008] == b"NVTALLOC"
assert struct.unpack_from("<I", mutable, 0x230008)[0] == 2
PY

# Verify the fault-injected boundary images are rejected by the NovaT checker.
for variant in bad-super bad-node bad-data; do
  image="$build_dir/$variant.img"
  python3 "$fixture_generator" --output "$image" --size-mb 32 \
    --variant "$variant" >/dev/null
  if ! python3 "$fixture_generator" --verify "$image" \
      --verify-variant "$variant" >/dev/null 2>&1; then
    fail "variant $variant did not exercise its injected fault"
  fi
  if python3 "$fixture_generator" --verify "$image" \
      --verify-variant good >/dev/null 2>&1; then
    fail "NovaT verifier accepted $variant"
  fi
done

btrfs_tool=""
mkfs_tool=""
if [[ -n "${BTRFS_PROGS_DIR:-}" ]]; then
  btrfs_tool="$BTRFS_PROGS_DIR/usr/bin/btrfs"
  mkfs_tool="$BTRFS_PROGS_DIR/usr/sbin/mkfs.btrfs"
  export LD_LIBRARY_PATH="$BTRFS_PROGS_DIR/usr/lib/x86_64-linux-gnu${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
else
  btrfs_tool="$(command -v btrfs 2>/dev/null || true)"
  mkfs_tool="$(command -v mkfs.btrfs 2>/dev/null || true)"
fi

if [[ -z "$btrfs_tool" || ! -x "$btrfs_tool" || -z "$mkfs_tool" || ! -x "$mkfs_tool" ]]; then
  if [[ "$require_tools" == "1" ]]; then
    fail "btrfs-progs (btrfs/mkfs.btrfs) is required but not available"
  fi
  echo "[btrfs-interop-test] SKIP: btrfs-progs not installed; deterministic boundary checks passed"
  echo "[btrfs-interop-test] PASS"
  exit 0
fi

echo "[btrfs-interop-test] External btrfs-progs boundary checks"
before="$(hash_file "$good_img")"
if ! "$btrfs_tool" inspect-internal dump-super "$good_img" \
    >"$log_dir/dump-super.log" 2>&1; then
  fail "btrfs dump-super did not recognize the fixture superblock"
fi
grep -qF 'magic			_BHRfS_M [match]' "$log_dir/dump-super.log" || \
  grep -qE 'magic[[:space:]]+_BHRfS_M' "$log_dir/dump-super.log" || \
  fail "btrfs dump-super did not report the Btrfs magic"
grep -qE 'csum_type[[:space:]]+3' "$log_dir/dump-super.log" || \
  fail "btrfs dump-super did not report BLAKE2b checksums"
[[ "$(hash_file "$good_img")" == "$before" ]] || \
  fail "btrfs dump-super modified the fixture"

before="$(hash_file "$good_img")"
if "$btrfs_tool" check --readonly "$good_img" \
    >"$log_dir/check.log" 2>&1; then
  fail "btrfs check unexpectedly accepted the NovaT fixture"
fi
grep -Eqi 'could not setup extent tree|cannot open file system' \
  "$log_dir/check.log" || \
  fail "btrfs check failed without the documented tree-setup boundary"
[[ "$(hash_file "$good_img")" == "$before" ]] || \
  fail "btrfs check modified the fixture"

before="$(hash_file "$good_img")"
"$btrfs_tool" inspect-internal dump-tree "$good_img" \
  >"$log_dir/dump-tree.log" 2>&1 || true
grep -Eqi "Couldn't setup device tree|unable to open" \
  "$log_dir/dump-tree.log" || \
  fail "btrfs dump-tree did not report the device-tree boundary"
[[ "$(hash_file "$good_img")" == "$before" ]] || \
  fail "btrfs dump-tree modified the fixture"

standard_img="$build_dir/standard-mkfs.img"
rm -f "$standard_img"
truncate -s 32M "$standard_img"
if ! "$mkfs_tool" -f --mixed "$standard_img" \
    >"$log_dir/mkfs.log" 2>&1; then
  fail "mkfs.btrfs could not create the standard comparison image"
fi
before="$(hash_file "$standard_img")"
if python3 "$fixture_generator" --verify "$standard_img" \
    >"$log_dir/novat-standard.log" 2>&1; then
  fail "NovaT verifier accepted a standard mkfs.btrfs image"
fi
[[ "$(hash_file "$standard_img")" == "$before" ]] || \
  fail "NovaT verifier modified the standard image"
python3 - "$standard_img" <<'PY'
import sys
raw = open(sys.argv[1], "rb").read()
assert raw[0x10000 + 0x40:0x10000 + 0x48] == b"_BHRfS_M"
assert raw[0x230000:0x230008] != b"NVTALLOC"
PY

echo "[btrfs-interop-test] PASS (external btrfs-progs boundary verified)"
