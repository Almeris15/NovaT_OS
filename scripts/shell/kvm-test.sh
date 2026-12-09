#!/usr/bin/env bash
# H2 KVM profile gate. Boots the BIOS and UEFI images with QEMU's KVM
# accelerator when the host exposes a usable /dev/kvm, and records a
# documented skip (exit 0) when it does not. Set KVM_REQUIRE=1 to turn a
# missing or unusable KVM device into a failure instead.
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
build_dir="${BUILD_DIR:-build/kvm-test}"
if [[ "$build_dir" != /* ]]; then build_dir="$repo_root/$build_dir"; fi
img_path="${OS_IMG:-$build_dir/os.img}"
if [[ "$img_path" != /* ]]; then img_path="$repo_root/$img_path"; fi
uefi_img="${UEFI_IMG:-$build_dir/uefi.img}"
if [[ "$uefi_img" != /* ]]; then uefi_img="$repo_root/$uefi_img"; fi
log_dir="$build_dir/log"
qemu_cmd="${QEMU:-qemu-system-x86_64}"
ovmf="${OVMF:-/usr/share/qemu/OVMF.fd}"
timeout_seconds="${KVM_TIMEOUT_SECONDS:-90}"
memory_size="${SMOKE_MEMORY:-128M}"
kvm_cpu="${KVM_CPU:-host}"
kvm_require="${KVM_REQUIRE:-0}"
kvm_require_uefi="${KVM_REQUIRE_UEFI:-0}"
qemu_pid=""
uefi_status="not-run"
uefi_reason=""

if [[ ! "$timeout_seconds" =~ ^[1-9][0-9]*$ ]]; then
  echo "[kvm-test] Invalid KVM_TIMEOUT_SECONDS: $timeout_seconds" >&2
  exit 2
fi
if [[ ! "$memory_size" =~ ^[1-9][0-9]*[KMG]$ ]]; then
  echo "[kvm-test] Invalid SMOKE_MEMORY: $memory_size" >&2
  exit 2
fi
for boolean_name in kvm_require kvm_require_uefi; do
  case "${!boolean_name}" in
    0|1) ;;
    *)
      echo "[kvm-test] $boolean_name must be 0 or 1: ${!boolean_name}" >&2
      exit 2
      ;;
  esac
done
if [[ ! -f "$img_path" ]]; then
  echo "[kvm-test] BIOS image not found: $img_path" >&2
  echo "[kvm-test] Run 'make all' first." >&2
  exit 2
fi
if [[ ! -x "$qemu_cmd" ]] && ! command -v "$qemu_cmd" >/dev/null 2>&1; then
  echo "[kvm-test] QEMU executable not found: $qemu_cmd" >&2
  exit 2
fi

mkdir -p "$log_dir"

cleanup() {
  if [[ -n "$qemu_pid" ]] && kill -0 "$qemu_pid" 2>/dev/null; then
    kill "$qemu_pid" 2>/dev/null || true
    wait "$qemu_pid" 2>/dev/null || true
  fi
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

host_cpu="unknown"
if [[ -r /proc/cpuinfo ]]; then
  host_cpu="$(grep -m1 '^model name' /proc/cpuinfo | cut -d: -f2- | sed 's/^ //' || true)"
  [[ -n "$host_cpu" ]] || host_cpu="unknown"
fi

write_profile() {
  local status="$1" reason="${2:-}"
  {
    echo "profile=KVM"
    echo "status=$status"
    if [[ -n "$reason" ]]; then echo "reason=$reason"; fi
    echo "kvm_device=/dev/kvm"
    echo "kvm_cpu=$kvm_cpu"
    echo "memory=$memory_size"
    echo "bios_firmware=SeaBIOS"
    echo "bios_machine=pc"
    echo "uefi_firmware=OVMF"
    echo "uefi_machine=q35"
    echo "uefi_status=$uefi_status"
    if [[ -n "$uefi_reason" ]]; then echo "uefi_reason=$uefi_reason"; fi
    echo "storage=IDE raw disk (BIOS), USB removable media (UEFI)"
    echo "input=PS/2"
    echo "qemu=$qemu_cmd"
    echo "qemu_version=$("$qemu_cmd" --version 2>/dev/null | head -n 1 || echo unknown)"
    echo "ovmf=$ovmf"
    echo "host_kernel=$(uname -srm 2>/dev/null || echo unknown)"
    echo "host_cpu=$host_cpu"
  } > "$log_dir/kvm-profile.txt"
}

require_marker() {
  local log="$1" marker="$2"
  if ! grep -qF -- "$marker" "$log"; then
    echo "[kvm-test] FAIL: missing marker '$marker' in $log" >&2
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
    if grep -Eiq 'panic|triple fault|fatal exception|===EXC_START===' "$log" 2>/dev/null; then
      echo "[kvm-test] FAIL: fatal boot condition" >&2
      tail -n 80 "$log" >&2 || true
      tail -n 40 "$qemu_log" >&2 || true
      return 1
    fi
    if [[ -n "$qemu_pid" ]] && ! kill -0 "$qemu_pid" 2>/dev/null; then
      echo "[kvm-test] FAIL: QEMU exited while waiting for '$marker'" >&2
      tail -n 80 "$log" >&2 || true
      tail -n 40 "$qemu_log" >&2 || true
      return 1
    fi
    sleep 0.25
  done
  echo "[kvm-test] FAIL: timed out waiting for '$marker'" >&2
  tail -n 80 "$log" >&2 || true
  tail -n 40 "$qemu_log" >&2 || true
  return 1
}

stop_qemu() {
  if [[ -n "$qemu_pid" ]] && kill -0 "$qemu_pid" 2>/dev/null; then
    kill "$qemu_pid" 2>/dev/null || true
    wait "$qemu_pid" 2>/dev/null || true
  fi
  qemu_pid=""
}

run_boot() {
  local profile="$1" machine="$2" image="$3" source="$4" firmware="$5"
  local serial_log="$log_dir/kvm-$profile.log"
  local qemu_log="$log_dir/qemu-kvm-$profile.log"
  local -a args=()

  : > "$serial_log"
  {
    echo "profile=$profile"
    echo "machine=$machine"
    echo "accel=kvm"
    echo "cpu=$kvm_cpu"
    echo "memory=$memory_size"
    echo "firmware=$firmware"
    echo "image=$image"
    "$qemu_cmd" --version | head -n 1
  } > "$qemu_log"

  args=(
    -machine "${machine},accel=kvm"
    -cpu "$kvm_cpu"
    -m "$memory_size"
    -display none
    -monitor none
    -serial "file:$serial_log"
    -no-reboot
  )
  if [[ "$firmware" == "uefi" ]]; then
    args+=(
      -bios "$ovmf"
      -drive "if=none,id=uefi,format=raw,file=$image"
      -device "qemu-xhci,id=xhci"
      -device "usb-storage,drive=uefi,bootindex=1"
    )
  else
    args+=(
      -drive "if=ide,media=disk,format=raw,file=$image"
      -boot c
    )
  fi

  "$qemu_cmd" "${args[@]}" >>"$qemu_log" 2>&1 &
  qemu_pid=$!

  wait_for_marker "[shell] ready" "$serial_log" "$timeout_seconds" "$qemu_log"
  require_marker "$serial_log" "[boot] contract v3 source=$source"
  require_marker "$serial_log" "[boot] Validated firmware memory map"
  require_marker "$serial_log" "[fb] console ready"
  stop_qemu

  echo "[kvm-test] $profile profile passed"
}

# Probe KVM with a paused vCPU so an unavailable or unusable device is reported
# before any profile boots. `timeout` kills the paused probe after 10 seconds,
# which is the expected success path.
kvm_reason=""
if [[ ! -e /dev/kvm ]]; then
  kvm_reason="/dev/kvm is not present"
elif [[ ! -r /dev/kvm || ! -w /dev/kvm ]]; then
  kvm_reason="/dev/kvm is not readable and writable by $(id -un 2>/dev/null || echo this user)"
else
  probe_log="$log_dir/kvm-probe.log"
  : > "$probe_log"
  probe_status=0
  timeout 10 "$qemu_cmd" -machine pc,accel=kvm -cpu "$kvm_cpu" -m 64M \
    -display none -monitor none -serial none -no-reboot -S \
    >>"$probe_log" 2>&1 || probe_status=$?
  if [[ "$probe_status" -eq 0 || "$probe_status" -eq 124 ]]; then
    :
  else
    kvm_reason="QEMU could not initialize KVM: $(tail -n 1 "$probe_log" 2>/dev/null || true)"
  fi
fi

if [[ -n "$kvm_reason" ]]; then
  if [[ "$kvm_require" == 1 ]]; then
    write_profile "failed" "$kvm_reason"
    echo "[kvm-test] FAIL: $kvm_reason" >&2
    exit 1
  fi
  write_profile "skipped" "$kvm_reason"
  echo "[kvm-test] SKIP: $kvm_reason"
  echo "[kvm-test] Enable KVM (/dev/kvm) and re-run 'make kvm-test' to exercise this profile."
  exit 0
fi

echo "[kvm-test] Booting the SeaBIOS pc profile under KVM"
run_boot bios pc "$img_path" BIOS bios

if [[ ! -f "$uefi_img" ]]; then
  uefi_reason="UEFI image not found: $uefi_img"
elif [[ ! -r "$ovmf" ]]; then
  uefi_reason="OVMF firmware not readable: $ovmf"
fi

if [[ -z "$uefi_reason" ]]; then
  echo "[kvm-test] Booting the OVMF q35 profile under KVM"
  run_boot uefi q35 "$uefi_img" UEFI uefi
  uefi_status="passed"
else
  if [[ "$kvm_require_uefi" == 1 ]]; then
    uefi_status="failed"
    write_profile "failed" "$uefi_reason"
    echo "[kvm-test] FAIL: $uefi_reason" >&2
    exit 1
  fi
  uefi_status="skipped"
  echo "[kvm-test] SKIP UEFI profile: $uefi_reason"
fi

write_profile "passed"
if [[ "$uefi_status" == "passed" ]]; then
  echo "[kvm-test] PASS: SeaBIOS pc and OVMF q35 reached the shell under KVM"
else
  echo "[kvm-test] PASS: SeaBIOS pc reached the shell under KVM (UEFI profile skipped)"
fi
