#!/usr/bin/env bash
# H2 VM matrix orchestrator. Runs every named VM profile this host can host,
# records PASS/FAIL/SKIP for each one, and writes the evidence summary to
# build/<...>/vm-matrix/log/vm-matrix.txt.
#
# The matrix is host-dependent by design:
#   - TCG and swtpm profiles run wherever QEMU (and swtpm/OVMF) are installed.
#   - The KVM profile runs only when /dev/kvm is usable.
#   - The VirtualBox profile runs only when VBoxManage is installed on the host.
# CI runs the TCG/swtpm subset through the individual gates; this target is the
# local VM-host matrix.
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
build_dir="${VM_MATRIX_BUILD_DIR:-${BUILD_DIR:-build}/vm-matrix}"
if [[ "$build_dir" != /* ]]; then build_dir="$repo_root/$build_dir"; fi
log_dir="$build_dir/log"
rows_file="$log_dir/vm-matrix-rows.tsv"
summary_file="$log_dir/vm-matrix.txt"

make_cmd="${MAKE:-make}"
qemu_cmd="${QEMU:-qemu-system-x86_64}"
ovmf="${OVMF:-/usr/share/qemu/OVMF.fd}"
swtpm_cmd="${SWTPM:-swtpm}"
docker_cmd="${DOCKER:-docker}"
docker_image="${VM_MATRIX_DOCKER_IMAGE:-novatos-build:latest}"
profiles="${VM_MATRIX_PROFILES:-all}"
include_virtualbox_storage="${VM_MATRIX_VIRTUALBOX_STORAGE:-0}"
failed=0

mkdir -p "$log_dir"
: > "$rows_file"

find_vboxmanage() {
  if [[ -n "${VBOXMANAGE:-}" && -x "${VBOXMANAGE}" ]]; then
    printf '%s\n' "$VBOXMANAGE"
    return 0
  fi
  if command -v VBoxManage >/dev/null 2>&1; then
    command -v VBoxManage
    return 0
  fi
  local candidate
  for candidate in \
    "/mnt/c/Program Files/Oracle/VirtualBox/VBoxManage.exe" \
    "/c/Program Files/Oracle/VirtualBox/VBoxManage.exe"; do
    if [[ -x "$candidate" ]]; then
      printf '%s\n' "$candidate"
      return 0
    fi
  done
  return 1
}

want_profile() {
  [[ "$profiles" == "all" || ",$profiles," == *",$1,"* ]]
}

record() {
  local name="$1" status="$2" target="$3" logs="$4" notes="$5"
  printf '%s\t%s\t%s\t%s\t%s\n' \
    "$name" "$status" "$target" "$logs" "$notes" >> "$rows_file"
  printf '[vm-matrix] %-4s %-22s %s\n' "$status" "$name" "$notes"
}

run_row() {
  local name="$1" target="$2" logs="$3" notes="$4"
  local row_log="$log_dir/$name.log"
  echo "[vm-matrix] Running $name: make $target"
  if "$make_cmd" -C "$repo_root" "$target" >>"$row_log" 2>&1; then
    if [[ "$target" == "kvm-test" ]]; then
      local kvm_profile="${BUILD_DIR:-build}/kvm-test/log/kvm-profile.txt"
      if grep -q '^status=skipped$' "$kvm_profile" 2>/dev/null; then
        local reason
        reason="$(sed -n 's/^reason=//p' "$kvm_profile" | head -n 1)"
        record "$name" SKIP "$target" "$logs" "${reason:-KVM accelerator unavailable}"
      elif grep -q '^status=passed$' "$kvm_profile" 2>/dev/null; then
        record "$name" PASS "$target" "$logs" "$notes"
      else
        record "$name" FAIL "$target" "$logs" \
          "$notes; no successful KVM profile evidence in $kvm_profile"
        failed=1
      fi
    else
      record "$name" PASS "$target" "$logs" "$notes"
    fi
  else
    record "$name" FAIL "$target" "$logs" "$notes; see $row_log"
    failed=1
  fi
}

run_row_docker() {
  local name="$1" target="$2" logs="$3" notes="$4"
  local row_log="$log_dir/$name.log"
  local uid gid
  uid="$(id -u)"
  gid="$(id -g)"
  echo "[vm-matrix] Running $name in Docker: make $target ($docker_image)"
  if "$docker_cmd" run --rm -u "$uid:$gid" -w /src \
      -v "$repo_root:/src" "$docker_image" make "$target" >>"$row_log" 2>&1; then
    record "$name" PASS "$target" "$logs" "$notes; runner=Docker $docker_image"
  else
    record "$name" FAIL "$target" "$logs" \
      "$notes; runner=Docker $docker_image; see $row_log"
    failed=1
  fi
}

qemu_ok=0
if [[ -x "$qemu_cmd" ]] || command -v "$qemu_cmd" >/dev/null 2>&1; then
  qemu_ok=1
fi
ovmf_ok=0
[[ -r "$ovmf" ]] && ovmf_ok=1
swtpm_ok=0
command -v "$swtpm_cmd" >/dev/null 2>&1 && swtpm_ok=1
kvm_ok=0
[[ -e /dev/kvm && -r /dev/kvm && -w /dev/kvm ]] && kvm_ok=1
vbox_path="$(find_vboxmanage || true)"
vbox_ok=0
[[ -n "$vbox_path" ]] && vbox_ok=1
docker_ok=0
if command -v "$docker_cmd" >/dev/null 2>&1 &&
   "$docker_cmd" image inspect "$docker_image" >/dev/null 2>&1; then
  docker_ok=1
fi

if [[ "$qemu_ok" != 1 ]]; then
  echo "[vm-matrix] FAIL: QEMU executable not found: $qemu_cmd" >&2
  record "host-prerequisites" FAIL "none" "$log_dir" "QEMU not found"
  failed=1
fi

if want_profile pc-q35-tcg; then
  if [[ "$qemu_ok" == 1 ]]; then
    run_row pc-q35-tcg platform-test \
      "${BUILD_DIR:-build}/log/" \
      "SeaBIOS pc+q35, TCG, ACPI/PCI discovery"
  else
    record pc-q35-tcg SKIP "platform-test" "$log_dir" "QEMU not found"
  fi
fi

if want_profile uefi-ovmf; then
  if [[ "$qemu_ok" == 1 && "$ovmf_ok" == 1 ]]; then
    run_row uefi-ovmf uefi-smoke-test \
      "${BUILD_DIR:-build}/log/" \
      "OVMF removable-media boot, TCG"
  else
    record uefi-ovmf SKIP "uefi-smoke-test" "$log_dir" \
      "OVMF firmware not readable: $ovmf"
  fi
fi

if want_profile swtpm-tpm; then
  if [[ "$qemu_ok" == 1 && "$swtpm_ok" == 1 ]]; then
    run_row swtpm-tpm tpm-test \
      "${BUILD_DIR:-build}/tpm-test/log/" \
      "swtpm TIS+CRB PCR read/extend, GetRandom, no-TPM boot"
  elif [[ "$docker_ok" == 1 ]]; then
    run_row_docker swtpm-tpm tpm-test \
      "${BUILD_DIR:-build}/tpm-test/log/" \
      "swtpm TIS+CRB PCR read/extend, GetRandom, no-TPM boot"
  else
    record swtpm-tpm SKIP "tpm-test" "$log_dir" \
      "swtpm not found and Docker image unavailable ($docker_image)"
  fi
fi

if want_profile swtpm-measured-boot; then
  if [[ "$qemu_ok" == 1 && "$swtpm_ok" == 1 && "$ovmf_ok" == 1 ]]; then
    run_row swtpm-measured-boot measured-boot-test \
      "${BUILD_DIR:-build}/measured-boot-test/log/" \
      "OVMF q35 + swtpm event log, PCR 8 reproducibility"
  elif [[ "$docker_ok" == 1 ]]; then
    run_row_docker swtpm-measured-boot measured-boot-test \
      "${BUILD_DIR:-build}/measured-boot-test/log/" \
      "OVMF q35 + swtpm event log, PCR 8 reproducibility"
  else
    record swtpm-measured-boot SKIP "measured-boot-test" "$log_dir" \
      "swtpm or OVMF unavailable and Docker image unavailable ($docker_image)"
  fi
fi

if want_profile kvm; then
  if [[ "$qemu_ok" == 1 && "$kvm_ok" == 1 ]]; then
    run_row kvm kvm-test \
      "${BUILD_DIR:-build}/kvm-test/log/" \
      "SeaBIOS pc + OVMF q35 under KVM"
  else
    if [[ ! -e /dev/kvm ]]; then
      kvm_reason="/dev/kvm is not present"
    else
      kvm_reason="/dev/kvm is not readable and writable by $(id -un 2>/dev/null || echo this user)"
    fi
    record kvm SKIP "kvm-test" "$log_dir" "$kvm_reason"
  fi
fi

if want_profile virtualbox; then
  if [[ "$vbox_ok" == 1 ]]; then
    export VDI_PATH="${VDI_PATH:-$build_dir/NovaT_OS-vbox.vdi}"
    # Keep the matrix VM separate from the user's default VirtualBox VM and its
    # disk. Reusing the default name with a different VDI path can corrupt the
    # host's media-registry association after a fresh image build.
    export VBOX_VM_NAME="${VM_MATRIX_VBOX_VM_NAME:-NovaT_OS-VM-Matrix-Runner-VirtualBox-BIOS}"
    run_row virtualbox virtualbox-test \
      "${BUILD_DIR:-build}/log/" \
      "VirtualBox 7.2.22+ BIOS/PIIX3, COM1, headless boot"
  else
    record virtualbox SKIP "virtualbox-test" "$log_dir" \
      "VBoxManage not found (host-only profile)"
  fi
fi

if want_profile virtualbox-storage; then
  if [[ "$vbox_ok" == 1 && "$include_virtualbox_storage" == 1 ]]; then
    run_row virtualbox-storage virtualbox-storage-test \
      "build/virtualbox-storage/log/" \
      "VirtualBox BIOS/PIIX3 IDE ATA PIO/DMA fixture"
  else
    record virtualbox-storage SKIP "virtualbox-storage-test" "$log_dir" \
      "set VM_MATRIX_VIRTUALBOX_STORAGE=1 to run the storage profile"
  fi
fi

{
  echo "# NovaT_OS H2 VM matrix"
  echo "recorded_at=$(date -u '+%Y-%m-%dT%H:%M:%SZ')"
  echo "git_commit=$(git -C "$repo_root" -c safe.directory="$repo_root" rev-parse HEAD 2>/dev/null || echo unknown)"
  echo "git_dirty=$(git -C "$repo_root" -c safe.directory="$repo_root" status --porcelain 2>/dev/null | wc -l)"
  echo "host_kernel=$(uname -srm 2>/dev/null || echo unknown)"
  echo "qemu=$qemu_cmd"
  echo "qemu_version=$("$qemu_cmd" --version 2>/dev/null | head -n 1 || echo unknown)"
  echo "ovmf=$ovmf"
  echo "swtpm=$swtpm_cmd"
  echo "virtualbox=${vbox_path:-unavailable}"
  echo "kvm_device=$([[ "$kvm_ok" == 1 ]] && echo /dev/kvm || echo unavailable)"
  echo ""
  echo "profile	status	target	logs	notes"
  cat "$rows_file"
} > "$summary_file.tmp"
mv "$summary_file.tmp" "$summary_file"

echo "[vm-matrix] Summary: $summary_file"
cat "$summary_file"

if [[ "$failed" == 1 ]]; then
  echo "[vm-matrix] FAIL: at least one host-supported profile failed" >&2
  exit 1
fi
echo "[vm-matrix] PASS: every host-supported VM profile passed (unavailable profiles skipped)"
