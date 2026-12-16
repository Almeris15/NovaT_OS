#!/usr/bin/env bash
# P6/G15 host-managed release lifecycle integration gate.
set -euo pipefail
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
build_root="${VM_RELEASE_BUILD_DIR:-build/vm-release}"
[[ "$build_root" == /* ]] || build_root="$root/$build_root"
tool="$root/scripts/python/vm-release.py"
qemu="${QEMU:-qemu-system-x86_64}"
code="${OVMF_CODE:-/usr/share/OVMF/OVMF_CODE_4M.fd}"
vars_template="${OVMF_VARS:-/usr/share/OVMF/OVMF_VARS_4M.fd}"
mkdir -p "$build_root"
build="$(mktemp -d "$build_root/run.XXXXXXXX")"
mkdir -p "$build/log"
[[ -r "$code" && -r "$vars_template" ]] || {
  echo "[vm-release] OVMF_CODE/OVMF_VARS files are required" >&2; exit 2; }
{
  echo "recorded_at=$(date -u +%Y-%m-%dT%H:%M:%SZ)"
  echo "git_commit=$(git -C "$root" rev-parse HEAD)"
  echo "git_dirty=$(if [[ -z "$(git -C "$root" status --porcelain)" ]]; then echo 0; else echo 1; fi)"
  echo "qemu=$("$qemu" --version | head -n 1)"
  echo "ovmf_code_sha256=$(sha256sum "$code" | awk '{print $1}')"
  echo "ovmf_vars_template_sha256=$(sha256sum "$vars_template" | awk '{print $1}')"
} > "$build/log/release-provenance.txt"

image="$build_root/os-uefi.img"
bundle1="$build/bundle-1"
bundle2="$build/bundle-2"
bundle_bad_boot="$build/bundle-bad-boot"
vm="$build/installed-vm"
backup="$build/backup"
restored="$build/restored-vm"
data="$build/persist.raw"

python3 "$tool" data --output "$data"
python3 "$root/scripts/python/create-btrfs-fixture.py" --verify "$data" \
  --verify-variant mutable
sentinel="$build/host-disk-sentinel"
printf 'must-not-change\n' > "$sentinel"
if python3 "$tool" data --output "$sentinel" >/dev/null 2>&1; then
  echo "[vm-release] overwrite refusal failed" >&2; exit 1
fi
grep -qx 'must-not-change' "$sentinel"

python3 "$tool" bundle --image "$image" --version 1.0.0 --output "$bundle1" \
  --provenance-file "$build_root/log/versions.txt"
upgrade_image="$build/os-uefi-upgrade.img"
cp "$image" "$upgrade_image"
# Change only the FAT16 volume serial. The filesystem contents and boot files
# remain intact, while the v1.0.1 bundle has a distinct, bootable image hash.
python3 - "$upgrade_image" <<'PY'
from pathlib import Path
import sys
p = Path(sys.argv[1])
with p.open("r+b") as image:
    header = bytearray(image.read(64))
    if len(header) != 64 or header[54:62] != b"FAT16   ":
        raise SystemExit("unexpected UEFI image filesystem; cannot make upgrade fixture")
    serial = int.from_bytes(header[39:43], "little") ^ 0x4E565431
    header[39:43] = serial.to_bytes(4, "little")
    image.seek(0)
    image.write(header)
PY
python3 "$tool" bundle --image "$upgrade_image" --version 1.0.1 --output "$bundle2" \
  --provenance-file "$build_root/log/versions.txt"
first_hash="$(sha256sum "$bundle1/novatos-1.0.0-uefi.img" | awk '{print $1}')"
upgrade_hash="$(sha256sum "$bundle2/novatos-1.0.1-uefi.img" | awk '{print $1}')"
[[ "$first_hash" != "$upgrade_hash" ]]
sha256sum "$bundle1"/novatos-1.0.0-uefi.img \
  "$bundle2"/novatos-1.0.1-uefi.img "$data" \
  >> "$build/log/release-provenance.txt"
python3 "$tool" verify "$bundle1"
cp -a "$bundle1" "$build/bundle-corrupt"
truncate -s 512 "$build/bundle-corrupt/novatos-1.0.0-uefi.img"
if python3 "$tool" verify "$build/bundle-corrupt" >/dev/null 2>&1; then
  echo "[vm-release] truncated bundle was accepted" >&2; exit 1
fi
cp -a "$bundle1" "$build/bundle-bad-digest"
python3 - "$build/bundle-bad-digest/novatos-1.0.0-uefi.img" <<'PY'
from pathlib import Path
import sys
p = Path(sys.argv[1])
with p.open("r+b") as image:
    image.seek(0)
    byte = image.read(1)
    image.seek(0)
    image.write(bytes([byte[0] ^ 1]))
PY
if python3 "$tool" verify "$build/bundle-bad-digest" >/dev/null 2>&1; then
  echo "[vm-release] digest-mismatched bundle was accepted" >&2; exit 1
fi
if python3 "$tool" verify "$build/bundle-missing" >/dev/null 2>&1; then
  echo "[vm-release] missing bundle was accepted" >&2; exit 1
fi
cp "$vars_template" "$build/vars-template-copy.fd"
python3 "$tool" install --bundle "$bundle1" --data "$data" \
  --ovmf-code "$code" --ovmf-vars "$vars_template" --destination "$vm"
python3 "$tool" verify "$vm"

qemu_pid=""
serial="$build/log/boot-serial.log"
stop_vm() {
  if [[ -n "$qemu_pid" ]]; then
    kill "$qemu_pid" 2>/dev/null || true
    wait "$qemu_pid" 2>/dev/null || true
    qemu_pid=""
  fi
}
trap stop_vm EXIT
boot_check() {
  local dir="$1" log="$2" marker="$3" iterations="${4:-600}"
  if [[ ! -e "$dir/OVMF_VARS.fd" ]]; then
    cp "$vars_template" "$dir/OVMF_VARS.fd"
  fi
  : > "$log"
  "$qemu" -machine q35 -accel tcg -cpu qemu64 -m 128M \
    -drive "if=pflash,format=raw,unit=0,readonly=on,file=$code" \
    -drive "if=pflash,format=raw,unit=1,file=$dir/OVMF_VARS.fd" \
    -drive "if=ide,index=0,media=disk,format=raw,file=$dir/boot.img" \
    -drive "if=ide,index=1,media=disk,format=raw,file=$dir/persist.raw" \
    -display none -serial "file:$log" >"$build/log/qemu.log" 2>&1 &
  qemu_pid=$!
  for _ in $(seq 1 "$iterations"); do
    if grep -Fq '[shell] ready' "$log" 2>/dev/null &&
       grep -Fq '[vm-storage] mounted ' "$log" 2>/dev/null &&
       grep -Fq "$marker" "$log" 2>/dev/null; then
      stop_vm
      return 0
    fi
    if ! kill -0 "$qemu_pid" 2>/dev/null; then break; fi
    sleep 0.1
  done
  tail -n 80 "$log" >&2 || true
  return 1
}

boot_check "$vm" "$serial" '[vm-storage-test] write PASS'
cp -a "$bundle2" "$build/bundle-incompatible-data"
python3 - "$build/bundle-incompatible-data/manifest.json" <<'PY'
import json
from pathlib import Path
import sys
path = Path(sys.argv[1])
manifest = json.loads(path.read_text())
# The installed volume is NVTALLOC version 2; claim version 3 so the
# incompatible-format preflight has a defined rejection case.
manifest["data_format"]["version"] = 3
path.write_text(json.dumps(manifest, indent=2) + "\n")
PY
boot_before="$(sha256sum "$vm/boot.img" | awk '{print $1}')"
if python3 "$tool" upgrade --bundle "$build/bundle-incompatible-data" \
     --vm "$vm" >/dev/null 2>&1; then
  echo "[vm-release] incompatible data-format upgrade was accepted" >&2
  exit 1
fi
[[ "$boot_before" == "$(sha256sum "$vm/boot.img" | awk '{print $1}')" ]]
python3 "$tool" upgrade --bundle "$bundle2" --vm "$vm"
boot_check "$vm" "$build/log/upgrade-serial.log" '[vm-storage-test] persistence PASS'
python3 "$tool" verify "$vm"

python3 "$tool" backup --vm "$vm" --destination "$backup"
cmp "$vm/vm.json" "$backup/vm.json"

# A correctly manifested but non-bootable candidate exercises recovery after
# an update has replaced the installed image, rather than only preflight reject.
python3 "$tool" bundle --image "$image" --version 1.0.2 --output "$bundle_bad_boot" \
  --provenance-file "$build_root/log/versions.txt"
python3 - "$bundle_bad_boot" <<'PY'
import hashlib, json
from pathlib import Path
import sys
directory = Path(sys.argv[1])
manifest = directory / "manifest.json"
doc = json.loads(manifest.read_text())
record = doc["artifacts"][0]
image = directory / record["name"]
image.write_bytes(image.read_bytes()[:512])
record["size"] = image.stat().st_size
record["sha256"] = hashlib.sha256(image.read_bytes()).hexdigest()
manifest.write_text(json.dumps(doc, indent=2) + "\n")
(directory / "SHA256SUMS").write_text(f"{record['sha256']}  {record['name']}\n")
PY
python3 "$tool" verify "$bundle_bad_boot"
python3 "$tool" upgrade --bundle "$bundle_bad_boot" --vm "$vm"
if boot_check "$vm" "$build/log/failed-upgrade-serial.log" '[shell] ready' 100; then
  echo "[vm-release] non-bootable upgrade unexpectedly reached the shell" >&2; exit 1
fi
stop_vm
if grep -Fq '[shell] ready' "$build/log/failed-upgrade-serial.log"; then
  echo "[vm-release] failed-upgrade fixture reached the shell without passing persistence checks" >&2
  exit 1
fi
python3 "$tool" rollback --backup "$backup" --vm "$vm"
boot_check "$vm" "$build/log/rollback-serial.log" '[vm-storage-test] persistence PASS'
python3 "$tool" verify "$vm"
cmp "$vm/vm.json" "$backup/vm.json"
python3 "$tool" restore --backup "$backup" --destination "$restored"
boot_check "$restored" "$build/log/restore-serial.log" '[vm-storage-test] persistence PASS'
python3 "$tool" verify "$restored"
cmp "$vm/vm.json" "$restored/vm.json"

cp -a "$backup" "$build/backup-corrupt"
printf X | dd of="$build/backup-corrupt/persist.raw" bs=1 seek=4096 conv=notrunc status=none
active_before="$(sha256sum "$vm/boot.img" "$vm/persist.raw" "$vm/OVMF_VARS.fd" | sha256sum | awk '{print $1}')"
if python3 "$tool" restore --backup "$build/backup-corrupt" \
     --destination "$build/should-not-exist" >/dev/null 2>&1; then
  echo "[vm-release] corrupt backup was accepted" >&2; exit 1
fi
[[ ! -e "$build/should-not-exist" ]]
active_after="$(sha256sum "$vm/boot.img" "$vm/persist.raw" "$vm/OVMF_VARS.fd" | sha256sum | awk '{print $1}')"
[[ "$active_before" == "$active_after" ]]
echo "[vm-release] PASS: bundle integrity, 128 MiB data, install, upgrade, rollback, backup/restore, q35 UEFI boot"
