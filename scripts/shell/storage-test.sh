#!/usr/bin/env bash
# K2a storage transport test.
#
# Boots the STORAGE_TEST image on SeaBIOS `pc` (ATA PIO + bus-master DMA) and
# `q35` (AHCI), with a deterministic fixture on the second drive. The kernel
# self-test must read the fixture, exercise the transport and the block cache,
# and write the scratch region. The host then verifies the fixture image:
# read-only sectors must be unchanged and the scratch sectors must contain the
# write pattern.
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
build_dir="${BUILD_DIR:-build/storage-test}"
if [[ "$build_dir" != /* ]]; then build_dir="$repo_root/$build_dir"; fi
img_path="${OS_IMG:-$build_dir/os.img}"
if [[ "$img_path" != /* ]]; then img_path="$repo_root/$img_path"; fi
fixture_dir="$build_dir/fixture"
log_dir="$build_dir/log"
qemu_cmd="${QEMU:-qemu-system-x86_64}"
timeout_seconds="${STORAGE_TEST_TIMEOUT_SECONDS:-120}"
memory_size="${SMOKE_MEMORY:-128M}"
fixture_size_mb="${STORAGE_FIXTURE_MB:-4}"
qemu_pid=""

if [[ ! "$timeout_seconds" =~ ^[1-9][0-9]*$ ]]; then
  echo "[storage-test] Invalid STORAGE_TEST_TIMEOUT_SECONDS: $timeout_seconds" >&2
  exit 2
fi
if [[ ! "$fixture_size_mb" =~ ^[1-9][0-9]*$ ]]; then
  echo "[storage-test] Invalid STORAGE_FIXTURE_MB: $fixture_size_mb" >&2
  exit 2
fi
if [[ ! -f "$img_path" ]]; then
  echo "[storage-test] OS image not found: $img_path" >&2
  exit 2
fi
if [[ ! -x "$qemu_cmd" ]] && ! command -v "$qemu_cmd" >/dev/null 2>&1; then
  echo "[storage-test] QEMU executable not found: $qemu_cmd" >&2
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
    echo "[storage-test] FAIL: missing marker '$marker' in $log" >&2
    echo "--- last 60 lines ---" >&2
    tail -n 60 "$log" >&2 || true
    return 1
  fi
}

require_absent() {
  local log="$1" pattern="$2" description="$3"
  if grep -Eiq -- "$pattern" "$log"; then
    echo "[storage-test] FAIL: $description (matched '$pattern')" >&2
    grep -Ein -- "$pattern" "$log" | tail -n 20 >&2 || true
    return 1
  fi
}

run_profile() {
  local machine="$1"
  local serial_log="$log_dir/storage-$machine.log"
  local qemu_log="$log_dir/qemu-storage-$machine.log"
  local fixture="$fixture_dir/fixture-$machine.img"

  python3 "$repo_root/scripts/python/create-storage-fixture.py" \
    --output "$fixture" --size-mb "$fixture_size_mb"

  echo "[storage-test] Booting $machine profile"
  : > "$serial_log"
  {
    echo "Profile: SeaBIOS, $machine, TCG, qemu64, $memory_size RAM, fixture $fixture"
    "$qemu_cmd" --version | head -n 1
  } > "$qemu_log"

  "$qemu_cmd" \
    -machine "$machine" \
    -accel tcg \
    -cpu qemu64 \
    -drive "if=ide,index=0,media=disk,format=raw,file=$img_path" \
    -drive "if=ide,index=1,media=disk,format=raw,file=$fixture,cache=directsync" \
    -boot c \
    -m "$memory_size" \
    -display none \
    -monitor none \
    -serial "file:$serial_log" \
    -no-reboot >>"$qemu_log" 2>&1 &
  qemu_pid=$!

  local deadline=$((SECONDS + timeout_seconds))
  local finished=0
  while (( SECONDS < deadline )); do
    if grep -qF "[storagetest] PASS" "$serial_log" 2>/dev/null; then
      finished=1
      break
    fi
    if grep -qF "[storagetest] FAIL" "$serial_log" 2>/dev/null; then
      echo "[storage-test] FAIL: kernel self-test reported a failure on $machine" >&2
      tail -n 80 "$serial_log" >&2 || true
      return 1
    fi
    if grep -Eiq 'panic|triple fault|fatal exception|===EXC_START===' \
        "$serial_log" "$qemu_log" 2>/dev/null; then
      echo "[storage-test] FAIL: panic or fatal exception on $machine" >&2
      tail -n 80 "$serial_log" >&2 || true
      return 1
    fi
    if ! kill -0 "$qemu_pid" 2>/dev/null; then
      echo "[storage-test] FAIL: QEMU exited before the self-test finished on $machine" >&2
      tail -n 80 "$serial_log" >&2 || true
      return 1
    fi
    sleep 0.25
  done

  kill "$qemu_pid" 2>/dev/null || true
  wait "$qemu_pid" 2>/dev/null || true
  qemu_pid=""

  if [[ "$finished" != 1 ]]; then
    echo "[storage-test] FAIL: timed out waiting for the self-test on $machine" >&2
    tail -n 80 "$serial_log" >&2 || true
    return 1
  fi

  require_marker "$serial_log" "[storagetest] fixture found"
  require_marker "$serial_log" "[storagetest] PASS"
  require_absent "$serial_log" '\[storagetest\] .*FAIL|\[storagetest\] FAIL' \
    "kernel self-test failure marker"

  if [[ "$machine" == "pc" ]]; then
    require_marker "$serial_log" "[storagetest] transport=ata"
    require_marker "$serial_log" "[storagetest] pio read PASS"
    require_marker "$serial_log" "[storagetest] pio write PASS"
    require_marker "$serial_log" "[storagetest] dma read PASS"
    require_marker "$serial_log" "[storagetest] dma write PASS"
  else
    require_marker "$serial_log" "[storagetest] transport=ahci"
    require_marker "$serial_log" "[storagetest] ahci read PASS"
    require_marker "$serial_log" "[storagetest] ahci write PASS"
  fi

  require_marker "$serial_log" "[storagetest] chunk read PASS"
  require_marker "$serial_log" "[storagetest] cache hit PASS"
  require_marker "$serial_log" "[storagetest] cache invalidate PASS"
  require_marker "$serial_log" "[storagetest] cache dirty writeback PASS"
  require_marker "$serial_log" "[storagetest] cache eviction PASS"
  require_marker "$serial_log" "[storagetest] cache dirty eviction PASS"

  if ! python3 "$repo_root/scripts/python/create-storage-fixture.py" --verify "$fixture"; then
    echo "[storage-test] FAIL: fixture verification failed on $machine" >&2
    return 1
  fi

  echo "[storage-test] $machine profile passed"
}

run_profile pc
run_profile q35

echo "[storage-test] PASS: ATA PIO, bus-master DMA, AHCI and block cache verified"
