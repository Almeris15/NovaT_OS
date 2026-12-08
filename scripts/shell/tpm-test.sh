#!/usr/bin/env bash
# Verify the no-TPM boot path and exercise TIS/CRB over QEMU's swtpm backend.
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
build_dir="${BUILD_DIR:-build/tpm-test}"
if [[ "$build_dir" != /* ]]; then build_dir="$repo_root/$build_dir"; fi
img_path="${OS_IMG:-$build_dir/os.img}"
if [[ "$img_path" != /* ]]; then img_path="$repo_root/$img_path"; fi
log_dir="$build_dir/log"
qemu_cmd="${QEMU:-qemu-system-x86_64}"
swtpm_cmd="${SWTPM:-swtpm}"
timeout_seconds="${TPM_TEST_TIMEOUT_SECONDS:-60}"
memory_size="${SMOKE_MEMORY:-128M}"
qemu_pid=""
swtpm_pid=""
runtime_dir=""

if [[ ! "$timeout_seconds" =~ ^[1-9][0-9]*$ ]]; then
  echo "[tpm-test] Invalid TPM_TEST_TIMEOUT_SECONDS: $timeout_seconds" >&2
  exit 2
fi
if [[ ! -f "$img_path" ]]; then
  echo "[tpm-test] OS image not found: $img_path" >&2
  exit 2
fi
if [[ ! -x "$qemu_cmd" ]] && ! command -v "$qemu_cmd" >/dev/null 2>&1; then
  echo "[tpm-test] QEMU executable not found: $qemu_cmd" >&2
  exit 2
fi
if [[ ! -x "$swtpm_cmd" ]] && ! command -v "$swtpm_cmd" >/dev/null 2>&1; then
  echo "[tpm-test] swtpm executable not found: $swtpm_cmd" >&2
  exit 2
fi

mkdir -p "$log_dir"

cleanup() {
  if [[ -n "$qemu_pid" ]] && kill -0 "$qemu_pid" 2>/dev/null; then
    kill "$qemu_pid" 2>/dev/null || true
    wait "$qemu_pid" 2>/dev/null || true
  fi
  if [[ -n "$swtpm_pid" ]] && kill -0 "$swtpm_pid" 2>/dev/null; then
    kill "$swtpm_pid" 2>/dev/null || true
    wait "$swtpm_pid" 2>/dev/null || true
  fi
  if [[ -n "$runtime_dir" && -d "$runtime_dir" ]]; then
    rm -rf -- "$runtime_dir"
  fi
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

require_marker() {
  local log="$1" marker="$2"
  if ! grep -qF -- "$marker" "$log"; then
    echo "[tpm-test] FAIL: missing marker '$marker' in $log" >&2
    tail -n 80 "$log" >&2 || true
    return 1
  fi
}

wait_for_marker() {
  local marker="$1" log="$2" seconds="$3" qemu_log="$4"
  local deadline=$((SECONDS + seconds))
  while (( SECONDS < deadline )); do
    if grep -qF -- "$marker" "$log" 2>/dev/null; then
      return 0
    fi
    if grep -Eiq 'panic|triple fault|fatal exception|\[tpm-test\] FAIL' "$log" 2>/dev/null; then
      echo "[tpm-test] FAIL: boot or TPM self-test failed" >&2
      tail -n 80 "$log" >&2 || true
      tail -n 40 "$qemu_log" >&2 || true
      tail -n 60 "$qemu_log.debug" >&2 || true
      tail -n 40 "$qemu_log.swtpm" >&2 || true
      return 1
    fi
    if [[ -n "$qemu_pid" ]] && ! kill -0 "$qemu_pid" 2>/dev/null; then
      echo "[tpm-test] FAIL: QEMU exited while waiting for '$marker'" >&2
      tail -n 80 "$log" >&2 || true
      tail -n 40 "$qemu_log" >&2 || true
      tail -n 60 "$qemu_log.debug" >&2 || true
      tail -n 40 "$qemu_log.swtpm" >&2 || true
      return 1
    fi
    sleep 0.25
  done
  echo "[tpm-test] FAIL: timed out waiting for '$marker'" >&2
  tail -n 80 "$log" >&2 || true
  tail -n 40 "$qemu_log" >&2 || true
  tail -n 60 "$qemu_log.debug" >&2 || true
  tail -n 40 "$qemu_log.swtpm" >&2 || true
  return 1
}

stop_qemu() {
  if [[ -n "$qemu_pid" ]] && kill -0 "$qemu_pid" 2>/dev/null; then
    kill "$qemu_pid" 2>/dev/null || true
    wait "$qemu_pid" 2>/dev/null || true
  fi
  qemu_pid=""
}

run_profile() {
  local profile="$1" device="${2:-}"
  local serial_log="$log_dir/tpm-$profile.log"
  local qemu_log="$log_dir/qemu-tpm-$profile.log"

  : > "$serial_log"
  {
    echo "Profile: q35, TCG, $profile, $memory_size RAM"
    "$qemu_cmd" --version | head -n 1
  } > "$qemu_log"

  local -a tpm_args=()
  if [[ -n "$device" ]]; then
    local control_socket="$runtime_dir/control.sock"
    local state_dir="$runtime_dir/state"
    mkdir -p "$state_dir"
    "$swtpm_cmd" socket --tpm2 --tpmstate "dir=$state_dir" \
      --ctrl "type=unixio,path=$control_socket" \
      >"$qemu_log.swtpm" 2>&1 &
    swtpm_pid=$!

    local socket_deadline=$((SECONDS + 10))
    while (( SECONDS < socket_deadline )) && [[ ! -S "$control_socket" ]]; do
      if ! kill -0 "$swtpm_pid" 2>/dev/null; then
        echo "[tpm-test] FAIL: swtpm exited during startup" >&2
        cat "$qemu_log.swtpm" >&2 || true
        return 1
      fi
      sleep 0.1
    done
    if [[ ! -S "$control_socket" ]]; then
      echo "[tpm-test] FAIL: swtpm did not create its command/control sockets" >&2
      cat "$qemu_log.swtpm" >&2 || true
      return 1
    fi
    tpm_args=(
      -chardev "socket,id=chrtpm,path=$control_socket"
      -tpmdev "emulator,id=tpm0,chardev=chrtpm"
      -device "tpm-$device,tpmdev=tpm0"
    )
  fi

  "$qemu_cmd" \
    -machine q35 \
    -accel tcg \
    -cpu qemu64 \
    -drive "if=ide,media=disk,format=raw,file=$img_path" \
    -boot c \
    -m "$memory_size" \
    -display none \
    -monitor none \
    -serial "file:$serial_log" \
    -no-reboot \
    -d cpu_reset,guest_errors \
    -D "$qemu_log.debug" \
    "${tpm_args[@]}" >>"$qemu_log" 2>&1 &
  qemu_pid=$!

  if [[ -n "$device" ]]; then
    wait_for_marker "[tpm-test] PASS" "$serial_log" "$timeout_seconds" "$qemu_log"
    # The TPM self-test runs early during initialization, before PCI/storage,
    # the scheduler, and the shell. Do not treat its PASS marker as proof that
    # boot completed; wait for the shell explicitly before tearing QEMU down.
    wait_for_marker "[shell] ready" "$serial_log" "$timeout_seconds" "$qemu_log"
    require_marker "$serial_log" "[tpm] ready interface=${device^^}"
    require_marker "$serial_log" "[tpm-test] PCR_Read/PCR_Extend PASS"
    require_marker "$serial_log" "[tpm-test] GetRandom PASS"
  else
    wait_for_marker "[shell] ready" "$serial_log" "$timeout_seconds" "$qemu_log"
    require_marker "$serial_log" "[tpm] disabled"
    require_marker "$serial_log" "[tpm-test] SKIP: no TPM interface"
  fi
  require_marker "$serial_log" "[shell] ready"
  stop_qemu

  if [[ -n "$device" ]]; then
    if kill -0 "$swtpm_pid" 2>/dev/null; then
      kill "$swtpm_pid" 2>/dev/null || true
      wait "$swtpm_pid" 2>/dev/null || true
    fi
    swtpm_pid=""
  fi
  echo "[tpm-test] $profile profile passed"
}

echo "[tpm-test] Verifying non-fatal no-TPM boot"
run_profile no-device

for interface in tis crb; do
  runtime_dir="$(mktemp -d "${TMPDIR:-/tmp}/novatos-tpm-test.XXXXXX")"
  echo "[tpm-test] Testing $interface through swtpm"
  run_profile "$interface" "$interface"
  runtime_dir=""
done

echo "[tpm-test] PASS: no-TPM boot, TIS and CRB, PCR read/extend, and GetRandom verified"
