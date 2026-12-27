#!/usr/bin/env bash
# Host-side btrfs-fsck diagnostic (F1) and conservative repair (F3).
#
# Walks the on-disk NovaT Btrfs filesystem/extent/checksum metadata of an image
# with scripts/python/create-btrfs-fixture.py's --verify-extents walk and, when
# the image carries an NVTALLOC state block, checks the allocator state as well.
# It is read-only unless --repair (or `make btrfs-repair`) is requested.
#
# --repair recomputes the checksum of one structurally valid metadata block,
# verifies the complete repaired copy (data checksums, trees, allocator), and
# only then atomically replaces the image. It refuses bad superblocks, bad
# data, and multiple damaged metadata blocks without modifying the image.
#
# Usage:
#   scripts/shell/btrfs-fsck.sh <image>
#   scripts/shell/btrfs-fsck.sh --repair <image>
#   make btrfs-fsck BTRFS_FSCK_IMAGE=<image>
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
fixture_generator="$repo_root/scripts/python/create-btrfs-fixture.py"
mode="check"
if [[ "${1:-}" == "--repair" ]]; then
  mode="repair"
  shift
fi
image="${1:-${BTRFS_FSCK_IMAGE:-}}"

if [[ -z "$image" ]]; then
  echo "[btrfs-fsck] Usage: $0 [--repair] <image> (or make btrfs-fsck BTRFS_FSCK_IMAGE=<image>)" >&2
  exit 2
fi
if [[ "$image" != /* ]]; then
  image="$repo_root/$image"
fi
if [[ ! -f "$image" ]]; then
  echo "[btrfs-fsck] Image not found: $image" >&2
  exit 2
fi
if ! command -v python3 >/dev/null 2>&1; then
  echo "[btrfs-fsck] python3 is required" >&2
  exit 2
fi

echo "[btrfs-fsck] Checking $image"
if [[ "$mode" == "repair" ]]; then
  if ! python3 "$fixture_generator" --repair "$image"; then
    echo "[btrfs-fsck] FAIL: repair refused for $image (image unchanged)" >&2
    exit 1
  fi
fi
# ALLOC_STATE_OFFSET = MIXED_CHUNK (0x200000) + 0x30000.
if python3 - "$image" <<'PY'
import sys
with open(sys.argv[1], "rb") as handle:
    handle.seek(0x230000)
    raise SystemExit(0 if handle.read(8) == b"NVTALLOC" else 1)
PY
then
  if ! python3 "$fixture_generator" --verify-alloc "$image"; then
    echo "[btrfs-fsck] FAIL: allocator state check failed for $image" >&2
    exit 1
  fi
  if ! extent_output="$(python3 "$fixture_generator" --verify-extents "$image" 2>&1)"; then
    # A base mutable fixture has no extent tree until its first mutation;
    # accept that only when the static mutable layout also verifies.
    if [[ "$extent_output" == *"root item for tree 2 is missing"* ]] && \
       python3 "$fixture_generator" --verify "$image" \
         --verify-variant mutable >/dev/null; then
      echo "[btrfs-fsck] Base mutable fixture has no extent tree yet; checked static layout and allocator"
    else
      printf '%s\n' "$extent_output" >&2
      echo "[btrfs-fsck] FAIL: extent-tree/tree cross-check failed for $image" >&2
      exit 1
    fi
  fi
else
  # Read-only fixtures have no NovaT allocator; validate the static fixture
  # layout (superblock, tree checksums, data and checksum tree) instead.
  if ! python3 "$fixture_generator" --verify "$image"; then
    echo "[btrfs-fsck] FAIL: read-only fixture verification failed for $image" >&2
    exit 1
  fi
  echo "[btrfs-fsck] No NVTALLOC state block; checked static fixture layout"
fi
if ! python3 "$fixture_generator" --verify-csums "$image" >/dev/null; then
  echo "[btrfs-fsck] FAIL: file data checksum verification failed for $image" >&2
  exit 1
fi

if [[ "$mode" == "repair" ]]; then
  echo "[btrfs-fsck] REPAIR PASS: $image"
else
  echo "[btrfs-fsck] PASS: $image"
fi
