#!/usr/bin/env bash
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
build_dir="$repo_root/build"

if [[ -d "$build_dir" ]]; then
  rm -rf "$build_dir"
  echo "[clean] Removed: $build_dir"
else
  echo "[clean] Nothing to do."
fi
