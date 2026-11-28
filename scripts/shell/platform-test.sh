#!/usr/bin/env bash
# Boot the same BIOS image on the SeaBIOS `pc` and `q35` machine types and
# require ACPI platform discovery plus a complete PCI listing on both. The
# pci-testdev device (1b36:0005) is added so the test can prove enumeration
# reaches a device that was not present at build time.
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
build_dir="${BUILD_DIR:-build}"
if [[ "$build_dir" != /* ]]; then build_dir="$repo_root/$build_dir"; fi
img_path="${OS_IMG:-$build_dir/os.img}"
if [[ "$img_path" != /* ]]; then img_path="$repo_root/$img_path"; fi
log_dir="$build_dir/log"
qemu_cmd="${QEMU:-qemu-system-x86_64}"
timeout_seconds="${PLATFORM_TIMEOUT_SECONDS:-60}"
memory_size="${SMOKE_MEMORY:-128M}"
qemu_pid=""

if [[ ! -f "$img_path" ]]; then
  echo "[platform-test] OS image not found: $img_path" >&2
  exit 2
fi
if [[ ! -x "$qemu_cmd" ]] && ! command -v "$qemu_cmd" >/dev/null 2>&1; then
  echo "[platform-test] QEMU executable not found: $qemu_cmd" >&2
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

require_marker() {
  local log="$1" marker="$2"
  if ! grep -qF -- "$marker" "$log"; then
    echo "[platform-test] FAIL: missing marker '$marker' in $log" >&2
    echo "--- last 40 lines ---" >&2
    tail -n 40 "$log" >&2
    return 1
  fi
}

require_regex() {
  local log="$1" pattern="$2" description="$3"
  if ! grep -qE -- "$pattern" "$log"; then
    echo "[platform-test] FAIL: $description (pattern '$pattern')" >&2
    echo "--- last 40 lines ---" >&2
    tail -n 40 "$log" >&2
    return 1
  fi
}

run_profile() {
  local machine="$1" host_bridge="$2"
  local serial_log="$log_dir/platform-$machine.log"
  local qemu_log="$log_dir/qemu-platform-$machine.log"

  echo "[platform-test] Booting $machine profile"
  : > "$serial_log"
  {
    echo "Profile: SeaBIOS, $machine, TCG, qemu64, $memory_size RAM, pci-testdev"
    "$qemu_cmd" --version | head -n 1
  } > "$qemu_log"

  "$qemu_cmd" \
    -machine "$machine" \
    -accel tcg \
    -cpu qemu64 \
    -drive if=ide,media=disk,format=raw,file="$img_path" \
    -boot c \
    -m "$memory_size" \
    -display none \
    -monitor none \
    -serial "file:$serial_log" \
    -device pci-testdev \
    -no-reboot >>"$qemu_log" 2>&1 &
  qemu_pid=$!

  local deadline=$((SECONDS + timeout_seconds))
  while (( SECONDS < deadline )); do
    if grep -qF "[shell] ready" "$serial_log" 2>/dev/null; then
      break
    fi
    if ! kill -0 "$qemu_pid" 2>/dev/null; then
      echo "[platform-test] FAIL: QEMU exited before the shell was ready" >&2
      tail -n 40 "$serial_log" >&2 2>/dev/null || true
      return 1
    fi
    sleep 0.25
  done

  kill "$qemu_pid" 2>/dev/null || true
  wait "$qemu_pid" 2>/dev/null || true
  qemu_pid=""

  require_marker "$serial_log" "[shell] ready"
  require_marker "$serial_log" "ACPI: interrupt delivery PIC fallback"
  require_regex "$serial_log" "ACPI: platform local_apic=0x[fF][eE][eE]00000 ioapic=0x[fF][eE][cC]00000" \
    "MADT LAPIC/IOAPIC addresses were not reported on $machine"
  require_regex "$serial_log" "ACPI: MADT summary: local_apics=[1-9]" \
    "MADT entries were not parsed on $machine"
  require_regex "$serial_log" "\\[PCI\\] [0-9a-f]{2}:[0-9a-f]{2}\\.[0-7] vendor=$host_bridge" \
    "expected host bridge $host_bridge missing from the $machine PCI list"
  require_regex "$serial_log" "\\[PCI\\] [0-9a-f]{2}:[0-9a-f]{2}\\.[0-7] vendor=0x1b36 device=0x0005" \
    "pci-testdev was not enumerated on $machine"
  require_regex "$serial_log" "\\[PCI\\] [0-9a-f]{2}:[0-9a-f]{2}\\.[0-7] vendor=0x1234 device=0x1111" \
    "VGA device was not enumerated on $machine"

  echo "[platform-test] $machine profile passed"
}

run_profile pc "0x8086 device=0x1237"
run_profile q35 "0x8086 device=0x29c0"

echo "[platform-test] PASS: ACPI discovery and PCI enumeration verified on pc and q35"
