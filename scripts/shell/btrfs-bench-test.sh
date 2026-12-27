#!/usr/bin/env bash
# F3 Btrfs throughput/latency benchmark gate.
#
# Boots BTRFS_BENCH_TEST=1 against a disposable writable fixture under TCG,
# records latency/throughput metrics from the guest's 100 Hz timer, and checks
# the image afterward. When the host exposes a usable /dev/kvm it runs the same
# profile under KVM; otherwise it records a documented SKIP (set
# BTRFS_BENCH_REQUIRE_KVM=1 to turn that skip into a failure).
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
build_dir="${BUILD_DIR:-build/btrfs-bench-test}"
if [[ "$build_dir" != /* ]]; then build_dir="$repo_root/$build_dir"; fi
img_path="${OS_IMG:-$build_dir/os.img}"
if [[ "$img_path" != /* ]]; then img_path="$repo_root/$img_path"; fi
fixture_dir="$build_dir/fixtures"
log_dir="$build_dir/log"
fixture_path="$fixture_dir/bench.img"
qemu_cmd="${QEMU:-qemu-system-x86_64}"
timeout_seconds="${BTRFS_BENCH_TIMEOUT_SECONDS:-240}"
kvm_timeout_seconds="${BTRFS_BENCH_KVM_TIMEOUT_SECONDS:-120}"
memory_size="${SMOKE_MEMORY:-128M}"
fixture_size_mb="${BTRFS_FIXTURE_MB:-32}"
fixture_generator="$repo_root/scripts/python/create-btrfs-fixture.py"
require_kvm="${BTRFS_BENCH_REQUIRE_KVM:-0}"
qemu_pid=""

if [[ ! "$timeout_seconds" =~ ^[1-9][0-9]*$ ]] || \
   [[ ! "$kvm_timeout_seconds" =~ ^[1-9][0-9]*$ ]]; then
  echo "[btrfs-bench-test] Invalid timeout value" >&2
  exit 2
fi
if [[ ! -f "$img_path" ]]; then
  echo "[btrfs-bench-test] OS image not found: $img_path" >&2
  exit 2
fi
if [[ ! -x "$qemu_cmd" ]] && ! command -v "$qemu_cmd" >/dev/null 2>&1; then
  echo "[btrfs-bench-test] QEMU executable not found: $qemu_cmd" >&2
  exit 2
fi
if ! command -v python3 >/dev/null 2>&1; then
  echo "[btrfs-bench-test] python3 is required" >&2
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
    echo "[btrfs-bench-test] FAIL: missing marker '$marker' in $log" >&2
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
      echo "[btrfs-bench-test] FAIL: panic or fatal exception while waiting for $description" >&2
      tail -n 140 "$log" >&2 || true
      return 1
    fi
    if ! kill -0 "$qemu_pid" 2>/dev/null; then
      echo "[btrfs-bench-test] FAIL: QEMU exited while waiting for $description" >&2
      tail -n 140 "$log" >&2 || true
      return 1
    fi
    sleep 0.25
  done
  echo "[btrfs-bench-test] FAIL: timed out waiting for $description" >&2
  tail -n 140 "$log" >&2 || true
  return 1
}

stop_qemu() {
  kill "$qemu_pid" 2>/dev/null || true
  wait "$qemu_pid" 2>/dev/null || true
  qemu_pid=""
}

make_fixture() {
  python3 "$fixture_generator" --output "$fixture_path" \
    --size-mb "$fixture_size_mb" --label NOVATBTRFSBENCH --variant mutable
  python3 "$fixture_generator" --verify "$fixture_path" \
    --verify-variant mutable >/dev/null
  python3 "$fixture_generator" --verify-alloc "$fixture_path" >/dev/null
}

parse_metrics() {
  local log="$1" accel="$2" output="$3"
  python3 - "$log" "$accel" "$output" <<'PY'
import math
import re
import sys

log_path, accel, output = sys.argv[1], sys.argv[2], sys.argv[3]
text = open(log_path, "r", encoding="utf-8", errors="replace").read()
metrics = {}
pattern = re.compile(
    r"\[btrfs-bench\] metric name=(\S+) ops=(\d+) bytes=(\d+) ticks=(\d+)")
for match in pattern.finditer(text):
    name = match.group(1)
    metrics[name] = (int(match.group(2)), int(match.group(3)),
                     int(match.group(4)))
required = {
    "meta-create": (8, 0),
    "meta-unlink": (8, 0),
    "commit-4k": (8, 8 * 4096),
    "write-1m": (16, 1024 * 1024),
    "read-warm-1m": (16, 1024 * 1024),
    "read-cold-1m": (16, 1024 * 1024),
    "unlink-1m": (1, 1024 * 1024),
}
missing = [name for name in required if name not in metrics]
if missing:
    print(f"missing metrics: {missing}", file=sys.stderr)
    sys.exit(1)
lines = [f"accel={accel}"]
for name in required:
    ops, payload, ticks = metrics[name]
    want_ops, want_bytes = required[name]
    if ops != want_ops or payload != want_bytes:
        print(f"metric {name} has ops={ops} bytes={payload}, expected "
              f"ops={want_ops} bytes={want_bytes}", file=sys.stderr)
        sys.exit(1)
    if ticks <= 0:
        print(f"metric {name} has non-positive ticks={ticks}", file=sys.stderr)
        sys.exit(1)
    ms = ticks * 10.0
    if payload > 0:
        mib_s = (payload / (1024.0 * 1024.0)) / (ms / 1000.0)
        detail = (f"{ms:.1f} ms, {mib_s:.3f} MiB/s "
                  f"({payload / (1024.0 * 1024.0):.2f} MiB)")
    else:
        detail = f"{ms:.1f} ms, {ms / ops:.1f} ms/op"
    print(f"[btrfs-bench-test] [{accel}] {name:12s} ops={ops} "
          f"bytes={payload} ticks={ticks} ({detail})")
    lines.append(f"metric name={name} ops={ops} bytes={payload} ticks={ticks}")
    if payload > 0:
        lines.append(f"throughput name={name} mib_per_s={mib_s:.4f}")
    else:
        lines.append(f"latency name={name} ms_per_op={ms / ops:.3f}")
with open(output, "w", encoding="utf-8") as handle:
    handle.write("\n".join(lines) + "\n")
PY
}

run_profile() {
  local accel="$1" seconds="$2"
  local serial_log="$log_dir/bench-$accel.log"
  local metrics_file="$log_dir/metrics-$accel.txt"
  local -a args=()

  echo "[btrfs-bench-test] Running $accel profile"
  make_fixture
  : > "$serial_log"
  args=(
    -machine "q35,accel=$accel"
    -m "$memory_size"
    -drive "if=ide,index=0,media=disk,format=raw,file=$img_path"
    -drive "if=ide,index=1,media=disk,format=raw,file=$fixture_path"
    -boot c
    -display none
    -monitor none
    -serial "file:$serial_log"
    -no-reboot
  )
  if [[ "$accel" == "kvm" ]]; then
    args+=(-cpu host)
  else
    args+=(-cpu qemu64)
  fi
  "$qemu_cmd" "${args[@]}" >>"$log_dir/qemu-$accel.log" 2>&1 &
  qemu_pid=$!
  wait_for_marker "$serial_log" '[btrfs-bench] PASS' "$seconds" \
    "the $accel benchmark"
  stop_qemu

  require_marker "$serial_log" '[btrfs-bench] fixture device='
  require_marker "$serial_log" '[btrfs-bench] mount PASS'
  require_marker "$serial_log" '[btrfs-bench] metadata operations PASS'
  require_marker "$serial_log" '[btrfs-bench] small write commits PASS'
  require_marker "$serial_log" '[btrfs-bench] 1 MiB write PASS'
  require_marker "$serial_log" '[btrfs-bench] 1 MiB warm read PASS'
  require_marker "$serial_log" '[btrfs-bench] 1 MiB cold read PASS'
  require_marker "$serial_log" '[btrfs-bench] 1 MiB unlink PASS'
  require_marker "$serial_log" '[btrfs-bench] PASS'
  if fatal_seen "$serial_log"; then
    echo "[btrfs-bench-test] FAIL: fatal exception during $accel benchmark" >&2
    exit 1
  fi
  parse_metrics "$serial_log" "$accel" "$metrics_file"
  python3 "$fixture_generator" --verify-alloc "$fixture_path" \
    --require-commit >/dev/null
  bash "$repo_root/scripts/shell/btrfs-fsck.sh" "$fixture_path" >/dev/null
  {
    echo "profile=$accel"
    echo "status=passed"
    echo "fixture=$fixture_path"
    "$qemu_cmd" --version | head -n 1
    uname -srm 2>/dev/null || true
  } > "$log_dir/profile-$accel.txt"
}

: > "$log_dir/qemu-tcg.log"
: > "$log_dir/qemu-kvm.log"
run_profile tcg "$timeout_seconds"

kvm_reason=""
if [[ ! -e /dev/kvm ]]; then
  kvm_reason="/dev/kvm is not present"
elif [[ ! -r /dev/kvm || ! -w /dev/kvm ]]; then
  kvm_reason="/dev/kvm is not readable and writable by $(id -un 2>/dev/null || echo this user)"
else
  probe_log="$log_dir/kvm-probe.log"
  : > "$probe_log"
  probe_status=0
  timeout 10 "$qemu_cmd" -machine q35,accel=kvm -cpu host -m 64M \
    -display none -monitor none -serial none -no-reboot -S \
    >>"$probe_log" 2>&1 || probe_status=$?
  if [[ "$probe_status" -ne 0 && "$probe_status" -ne 124 ]]; then
    kvm_reason="QEMU could not initialize KVM: $(tail -n 1 "$probe_log" 2>/dev/null || true)"
  fi
fi

if [[ -n "$kvm_reason" ]]; then
  {
    echo "profile=KVM"
    echo "status=skipped"
    echo "reason=$kvm_reason"
  } > "$log_dir/profile-kvm.txt"
  if [[ "$require_kvm" == "1" ]]; then
    echo "[btrfs-bench-test] FAIL: KVM required but unavailable: $kvm_reason" >&2
    exit 1
  fi
  echo "[btrfs-bench-test] SKIP KVM: $kvm_reason"
else
  run_profile kvm "$kvm_timeout_seconds"
fi

cat "$log_dir"/metrics-tcg.txt > "$log_dir/metrics.txt"
if [[ -f "$log_dir/metrics-kvm.txt" ]]; then
  cat "$log_dir/metrics-kvm.txt" >> "$log_dir/metrics.txt"
fi
if [[ -n "$kvm_reason" ]]; then
  echo "kvm=skipped reason=$kvm_reason" >> "$log_dir/metrics.txt"
else
  echo "kvm=passed" >> "$log_dir/metrics.txt"
fi
echo "[btrfs-bench-test] PASS (metrics: $log_dir/metrics.txt)"
