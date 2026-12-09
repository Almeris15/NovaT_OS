#!/usr/bin/env bash
set -euo pipefail

# VirtualBox 7.2.22+ BIOS profile helper.

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
build_dir="${BUILD_DIR:-build}"
if [[ "$build_dir" != /* ]]; then build_dir="$repo_root/$build_dir"; fi
img_path="${OS_IMG:-$build_dir/os.img}"
if [[ "$img_path" != /* ]]; then img_path="$repo_root/$img_path"; fi
vdi_path="${VDI_PATH:-$build_dir/NovaT_OS-vbox.vdi}"
if [[ "$vdi_path" != /* ]]; then vdi_path="$repo_root/$vdi_path"; fi
vm_name="${VBOX_VM_NAME:-NovaT_OS-VirtualBox-BIOS}"
serial_log="${VBOX_SERIAL_LOG:-$build_dir/log/virtualbox-serial.log}"
profile_log="${VBOX_PROFILE_LOG:-$build_dir/log/virtualbox-profile.txt}"
machine_log="${VBOX_MACHINE_LOG:-$build_dir/log/virtualbox-machine.txt}"
vbox_acpi="${VBOX_ACPI:-on}"
vbox_ioapic="${VBOX_IOAPIC:-on}"
vbox_hpet="${VBOX_HPET:-on}"
vbox_pae="${VBOX_PAE:-off}"
vbox_start="${VBOX_START:-0}"
timeout_seconds="${VBOX_TEST_TIMEOUT_SECONDS:-60}"
fixture_path="${VBOX_FIXTURE_PATH:-}"
fixture_media_path="$fixture_path"
fixture_vdi_path=""
fixture_verified_path=""
fixture_is_raw=0
host_cpu="${VBOX_HOST_CPU:-}"

for log_var in serial_log profile_log machine_log; do
  if [[ "${!log_var}" != /* ]]; then
    printf -v "$log_var" '%s/%s' "$repo_root" "${!log_var}"
  fi
done

for boolean_name in vbox_acpi vbox_ioapic vbox_hpet vbox_pae; do
  case "${!boolean_name}" in
    on|off) ;;
    *)
      echo "[virtualbox] $boolean_name must be 'on' or 'off': ${!boolean_name}" >&2
      exit 2
      ;;
  esac
done

if [[ ! -f "$img_path" ]]; then
  echo "[virtualbox] BIOS image not found: $img_path" >&2
  echo "[virtualbox] Run 'make smoke-test' first." >&2
  exit 1
fi

find_vboxmanage() {
  if [[ -n "${VBOXMANAGE:-}" && -x "$VBOXMANAGE" ]]; then
    printf '%s\n' "$VBOXMANAGE"
    return
  fi
  if command -v VBoxManage >/dev/null 2>&1; then
    command -v VBoxManage
    return
  fi
  local candidate
  for candidate in \
    "/mnt/c/Program Files/Oracle/VirtualBox/VBoxManage.exe" \
    "/c/Program Files/Oracle/VirtualBox/VBoxManage.exe" \
    "${SYSTEMROOT:-}/Program Files/Oracle/VirtualBox/VBoxManage.exe"; do
    if [[ -n "$candidate" && -x "$candidate" ]]; then
      printf '%s\n' "$candidate"
      return
    fi
  done
  echo "[virtualbox] VBoxManage not found." >&2
  if [[ -f /.dockerenv || -f /run/.containerenv ]]; then
    echo "[virtualbox] This is a container. VirtualBox is a host application:" >&2
    echo "[virtualbox] run 'make virtualbox-vm' on the host (WSL or Git Bash)," >&2
    echo "[virtualbox] not through 'docker run'." >&2
  fi
  echo "[virtualbox] Install VirtualBox 7.2.22 or later, or set VBOXMANAGE." >&2
  return 1
}

vboxmanage="$(find_vboxmanage)"
version_output="$("$vboxmanage" --version 2>/dev/null || true)"
if [[ "$version_output" =~ ^([0-9]+)\.([0-9]+)\.([0-9]+) ]]; then
  major="${BASH_REMATCH[1]}"
  minor="${BASH_REMATCH[2]}"
  patch="${BASH_REMATCH[3]}"
  if (( major < 7 || (major == 7 && minor < 2) || (major == 7 && minor == 2 && patch < 22) )); then
    echo "[virtualbox] Unsupported VirtualBox $major.$minor.$patch; require 7.2.22 or later." >&2
    exit 2
  fi
else
  echo "[virtualbox] Could not parse VirtualBox version: $version_output" >&2
  exit 2
fi

# VBoxManage may be a native Windows binary when this script runs under WSL or
# Git Bash, while the build paths are POSIX. Git Bash rewrites POSIX arguments
# for Windows executables, but WSL does not, so translate paths explicitly.
vbox_is_windows=0
case "$(basename "$vboxmanage")" in
  *.exe|*.EXE) vbox_is_windows=1 ;;
esac

vbox_path() {
  if (( ! vbox_is_windows )); then
    printf '%s\n' "$1"
    return
  fi
  if command -v wslpath >/dev/null 2>&1; then
    wslpath -w "$1"
  elif command -v cygpath >/dev/null 2>&1; then
    cygpath -w "$1"
  else
    printf '%s\n' "$1"
  fi
}

mkdir -p "$build_dir" "$build_dir/log" 2>/dev/null || true
for log_path in "$serial_log" "$profile_log" "$machine_log"; do
  mkdir -p "$(dirname "$log_path")" 2>/dev/null || true
done
if [[ ! -w "$build_dir" || ! -w "$build_dir/log" ]]; then
  echo "[virtualbox] Build directory is not writable: $build_dir" >&2
  echo "[virtualbox] Docker builds leave root-owned files behind. Run this" >&2
  echo "[virtualbox] helper with 'wsl -u root', or rebuild with docker --user." >&2
  exit 1
fi
if [[ -z "$host_cpu" && -r /proc/cpuinfo ]]; then
  host_cpu="$(sed -n 's/^model name[[:space:]]*:[[:space:]]*//p' /proc/cpuinfo | head -n 1)"
fi
if [[ -z "$host_cpu" ]]; then host_cpu="unknown"; fi
{
  echo "profile=VirtualBox 7.2.22+ BIOS PIIX3"
  echo "recorded_at=$(date -u '+%Y-%m-%dT%H:%M:%SZ')"
  echo "git_commit=$(git -C "$repo_root" -c safe.directory="$repo_root" rev-parse HEAD 2>/dev/null || echo unknown)"
  echo "git_dirty=$(git -C "$repo_root" -c safe.directory="$repo_root" status --porcelain 2>/dev/null | wc -l)"
  echo "virtualbox=$version_output"
  echo "vboxmanage=$vboxmanage"
  echo "firmware=bios"
  echo "chipset=PIIX3/440FX"
  echo "cpu=1 host_cpu=$host_cpu"
  echo "memory=128 MiB"
  echo "acpi=$vbox_acpi"
  echo "ioapic=$vbox_ioapic"
  echo "hpet=$vbox_hpet"
  echo "pae=$vbox_pae"
  echo "storage=IDE PIIX4 primary master"
  echo "fixture=$fixture_path"
  echo "fixture_media=$fixture_media_path"
  echo "serial=$serial_log"
  echo "legacy_pit=fallback"
  echo "legacy_ps2=fallback"
} > "$profile_log"

vdi_created=0
if [[ -f "$vdi_path" ]]; then
  echo "[virtualbox] Reusing VDI: $vdi_path"
else
  echo "[virtualbox] Converting BIOS raw image to VDI"
  "$vboxmanage" convertfromraw "$(vbox_path "$img_path")" "$(vbox_path "$vdi_path")" --format VDI
  vdi_created=1
fi

if "$vboxmanage" showvminfo "$vm_name" >/dev/null 2>&1; then
  echo "[virtualbox] VM already exists: $vm_name"
else
  echo "[virtualbox] Creating BIOS VM: $vm_name"
  "$vboxmanage" createvm --name "$vm_name" --ostype Other_64 --register
fi

"$vboxmanage" modifyvm "$vm_name" \
  --firmware bios \
  --chipset piix3 \
  --memory 128 \
  --cpus 1 \
  --acpi "$vbox_acpi" \
  --ioapic "$vbox_ioapic" \
  --hpet "$vbox_hpet" \
  --pae "$vbox_pae" \
  --rtc-use-utc off \
  --boot1 disk --boot2 none --boot3 none --boot4 none \
  --graphicscontroller vboxvga \
  --vram 16 \
  --audio none \
  --nic1 none \
  --uart1 0x3F8 4 \
  --uartmode1 file "$(vbox_path "$serial_log")"

if ! "$vboxmanage" showmediuminfo disk "$(vbox_path "$vdi_path")" >/dev/null 2>&1; then
  :
fi

# Ensure this VM has an IDE controller. The machine-readable snapshot is
# intentionally captured after attachment below, so do not use an old snapshot
# (possibly from another VM) to decide whether to create the controller.
"$vboxmanage" storagectl "$vm_name" --name IDE --add ide --controller PIIX4 \
  >/dev/null 2>&1 || true

if (( vdi_created )); then
  # A rebuilt image keeps the UUID the VM and media registry already reference,
  # so an existing machine definition stays valid after a clean rebuild.
  old_uuid="$("$vboxmanage" showvminfo "$vm_name" --machinereadable 2>/dev/null |
    tr -d '\r' |
    sed -n 's/^"IDE-ImageUUID-0-0"="\([^"]*\)"$/\1/p')"
  if [[ -n "$old_uuid" ]]; then
    "$vboxmanage" internalcommands sethduuid "$(vbox_path "$vdi_path")" "$old_uuid"
  fi
fi

# Always (re)attach the current VDI. A clean rebuild removes build/ and creates
# a VDI with a new UUID, so leaving the previous attachment in place would make
# the VM fail to power on with an inaccessible medium.
"$vboxmanage" storageattach "$vm_name" --storagectl IDE --port 0 --device 0 \
  --type hdd --medium "$(vbox_path "$vdi_path")"

if [[ -n "$fixture_path" && -f "$fixture_path" ]]; then
  case "${fixture_path##*.}" in
    img|raw|bin)
      fixture_is_raw=1
      fixture_vdi_path="${fixture_path}.vdi"
      fixture_verified_path="${fixture_path}.verified.img"
      if [[ -f "$fixture_vdi_path" ]]; then
        # This is the deterministic, generated companion to the raw fixture.
        # Detach/delete it before recreating from the current fixture bytes.
        "$vboxmanage" storageattach "$vm_name" --storagectl IDE --port 0 --device 1 \
          --type hdd --medium none >/dev/null 2>&1 || true
        "$vboxmanage" closemedium disk "$(vbox_path "$fixture_vdi_path")" --delete \
          >/dev/null 2>&1 || true
        rm -f -- "$fixture_vdi_path"
      fi
      "$vboxmanage" convertfromraw "$(vbox_path "$fixture_path")" \
        "$(vbox_path "$fixture_vdi_path")" --format VDI
      fixture_media_path="$fixture_vdi_path"
      ;;
  esac
  "$vboxmanage" storageattach "$vm_name" --storagectl IDE --port 0 --device 1 \
    --type hdd --medium "$(vbox_path "$fixture_media_path")"
fi

"$vboxmanage" showvminfo "$vm_name" --machinereadable > "$machine_log"
if [[ -n "$fixture_path" && -f "$fixture_path" ]]; then
  echo "fixture_media=$fixture_media_path" >> "$profile_log"
fi

echo "[virtualbox] Profile created"
echo "[virtualbox] VirtualBox: $major.$minor.$patch"
echo "[virtualbox] VDI: $vdi_path"
echo "[virtualbox] Serial: $serial_log"
echo "[virtualbox] Profile metadata: $profile_log"

if [[ "$vbox_start" == "1" ]]; then
  : > "$serial_log"
  echo "[virtualbox] Starting headless test"
  "$vboxmanage" startvm "$vm_name" --type headless >/dev/null
  deadline=$((SECONDS + timeout_seconds))
  while (( SECONDS < deadline)); do
    shell_ready=0
    grep -Fq "[shell] ready" "$serial_log" 2>/dev/null && shell_ready=1
    storage_ready=1
    if [[ -n "$fixture_path" ]]; then
      storage_ready=0
      grep -Fq "[storagetest] PASS" "$serial_log" 2>/dev/null && storage_ready=1
    fi
    if (( shell_ready && storage_ready)); then
      sleep 1
      if grep -Eiq 'panic|triple fault|fatal exception|===EXC_START===' \
          "$serial_log" 2>/dev/null; then
        "$vboxmanage" controlvm "$vm_name" poweroff >/dev/null 2>&1 || true
        echo "result=FAIL" >> "$profile_log"
        echo "failure=fatal marker observed" >> "$profile_log"
        echo "[virtualbox] FAIL: fatal marker observed" >&2
        exit 1
      fi
      if [[ -n "$fixture_path" ]]; then
        if grep -Fq "[storagetest] transport=ahci" "$serial_log" 2>/dev/null ||
           ! grep -Fq "[storagetest] transport=ata" "$serial_log" 2>/dev/null; then
          "$vboxmanage" controlvm "$vm_name" poweroff >/dev/null 2>&1 || true
          echo "result=FAIL" >> "$profile_log"
          echo "failure=IDE/ATA transport was not selected" >> "$profile_log"
          echo "[virtualbox] FAIL: IDE/ATA transport was not selected" >&2
          exit 1
        fi
        for marker in \
          "[storagetest] pio read PASS" \
          "[storagetest] pio write PASS" \
          "[storagetest] dma read PASS" \
          "[storagetest] dma write PASS"; do
          if ! grep -Fq "$marker" "$serial_log" 2>/dev/null; then
            "$vboxmanage" controlvm "$vm_name" poweroff >/dev/null 2>&1 || true
            echo "result=FAIL" >> "$profile_log"
            echo "failure=missing marker: $marker" >> "$profile_log"
            echo "[virtualbox] FAIL: missing marker '$marker'" >&2
            exit 1
          fi
        done
      fi
      "$vboxmanage" controlvm "$vm_name" poweroff >/dev/null 2>&1 || true
      if [[ -n "$fixture_path" ]]; then
        if (( fixture_is_raw )); then
          # Verify the guest-written VDI contents, then independently ensure
          # the source raw fixture remained unchanged.
          "$vboxmanage" clonemedium disk "$(vbox_path "$fixture_vdi_path")" \
            "$(vbox_path "$fixture_verified_path")" --format RAW >/dev/null
          python3 "$repo_root/scripts/python/create-storage-fixture.py" \
            --verify "$fixture_verified_path"
          python3 "$repo_root/scripts/python/create-storage-fixture.py" \
            --verify "$fixture_path"
        else
          python3 "$repo_root/scripts/python/create-storage-fixture.py" \
            --verify "$fixture_path"
        fi
        echo "[virtualbox] PASS: ATA PIO/DMA and [shell] ready"
      else
        echo "[virtualbox] PASS: $vm_name reached [shell] ready"
      fi
      echo "result=PASS" >> "$profile_log"
      echo "serial_log=$serial_log" >> "$profile_log"
      echo "machine_log=$machine_log" >> "$profile_log"
      exit 0
    fi
    state="$("$vboxmanage" showvminfo "$vm_name" --machinereadable 2>/dev/null |
      sed -n 's/^VMState="\\([^"]*\\)"$/\\1/p')"
    if [[ "$state" != "running" && -n "$state" ]]; then
      break
    fi
    sleep 0.2
  done
  "$vboxmanage" controlvm "$vm_name" poweroff >/dev/null 2>&1 || true
  echo "result=FAIL" >> "$profile_log"
  if [[ -n "$fixture_path" ]]; then
    echo "failure=timed out waiting for shell readiness and storage-test PASS" \
      >> "$profile_log"
    echo "[virtualbox] FAIL: timed out waiting for shell readiness and storage-test PASS" >&2
  else
    echo "failure=timed out waiting for [shell] ready" >> "$profile_log"
    echo "[virtualbox] FAIL: timed out waiting for [shell] ready" >&2
  fi
  tail -n 80 "$serial_log" >&2 || true
  exit 1
fi

echo "[virtualbox] Start GUI: $vboxmanage startvm \"$vm_name\" --type gui"
