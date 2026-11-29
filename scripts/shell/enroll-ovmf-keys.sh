#!/usr/bin/env bash
set -euo pipefail

# T0 Secure Boot enrollment tool (QEMU / OVMF).
#
# Builds the loader-signing key hierarchy (PK, KEK, db), writes an OVMF variable
# store with Secure Boot enabled and those keys enrolled, and signs BOOTX64.EFI
# with the db key so firmware will load it. The kernel key used by the loader is
# a separate key pair managed by scripts/python/novat-sign.py.
#
# The same procedure applies to a physical machine in setup mode (vendor
# firmware UI or `sbctl enroll-keys`); see docs/reference/SECURE_BOOT.md.
#
# Usage:
#   scripts/shell/enroll-ovmf-keys.sh [--force]
#
# Environment overrides: KEY_DIR, OUT_DIR, LOADER, OVMF_CODE, OVMF_VARS,
# OWNER_GUID, VALID_DAYS.

KEY_DIR=${KEY_DIR:-build/secureboot/keys}
OUT_DIR=${OUT_DIR:-build/secureboot}
LOADER=${LOADER:-build/EFI/BOOT/BOOTX64.EFI}
OVMF_CODE=${OVMF_CODE:-/usr/share/OVMF/OVMF_CODE_4M.secboot.fd}
OVMF_VARS=${OVMF_VARS:-/usr/share/OVMF/OVMF_VARS_4M.fd}
OWNER_GUID=${OWNER_GUID:-4e6f7661-744f-5330-0000-000000000001}
VALID_DAYS=${VALID_DAYS:-3650}
FORCE=0

for argument in "$@"; do
    case "$argument" in
        --force) FORCE=1 ;;
        -h|--help) sed -n '2,20p' "${BASH_SOURCE[0]}"; exit 0 ;;
        *) echo "[secureboot-enroll] ERROR: unknown argument: $argument" >&2; exit 2 ;;
    esac
done

for tool in openssl sbsign virt-fw-vars; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        echo "[secureboot-enroll] ERROR: $tool is required (apt install sbsigntool python3-virt-firmware openssl)" >&2
        exit 2
    fi
done
if [[ ! -f "$LOADER" ]]; then
    echo "[secureboot-enroll] ERROR: loader not found: $LOADER (run 'make uefi-image' first)" >&2
    exit 2
fi
if [[ ! -r "$OVMF_CODE" || ! -r "$OVMF_VARS" ]]; then
    echo "[secureboot-enroll] ERROR: OVMF Secure Boot firmware not found:" >&2
    echo "[secureboot-enroll]   code=$OVMF_CODE" >&2
    echo "[secureboot-enroll]   vars=$OVMF_VARS" >&2
    echo "[secureboot-enroll] Install the 'ovmf' package or set OVMF_CODE/OVMF_VARS." >&2
    exit 2
fi

mkdir -p "$KEY_DIR" "$OUT_DIR"

make_key() {
    local name="$1"
    local subject="$2"
    if [[ -f "$KEY_DIR/$name.key" && -f "$KEY_DIR/$name.crt" && "$FORCE" -eq 0 ]]; then
        echo "[secureboot-enroll] reusing $KEY_DIR/$name.key"
        return
    fi
    echo "[secureboot-enroll] generating $name key and self-signed certificate"
    openssl req -new -x509 -newkey rsa:2048 -sha256 -nodes \
        -days "$VALID_DAYS" \
        -keyout "$KEY_DIR/$name.key" -out "$KEY_DIR/$name.crt" \
        -subj "$subject" \
        -addext "basicConstraints=critical,CA:TRUE" \
        -addext "keyUsage=critical,digitalSignature,keyCertSign,cRLSign" \
        >/dev/null 2>&1
    chmod 0600 "$KEY_DIR/$name.key"
}

make_key pk  "/CN=NovaT_OS Platform Key/"
make_key kek "/CN=NovaT_OS Key Exchange Key/"
make_key db  "/CN=NovaT_OS Image Signing Key/"

VARS_OUT="$OUT_DIR/OVMF_VARS.secboot.fd"
SIGNED_LOADER="$OUT_DIR/BOOTX64.EFI"

echo "[secureboot-enroll] enrolling PK/KEK/db into $VARS_OUT"
virt-fw-vars --input "$OVMF_VARS" --output "$VARS_OUT" \
    --set-pk "$OWNER_GUID" "$KEY_DIR/pk.crt" \
    --add-kek "$OWNER_GUID" "$KEY_DIR/kek.crt" \
    --add-db "$OWNER_GUID" "$KEY_DIR/db.crt" \
    --sb >/dev/null

echo "[secureboot-enroll] signing $LOADER -> $SIGNED_LOADER"
sbsign --key "$KEY_DIR/db.key" --cert "$KEY_DIR/db.crt" \
    --output "$SIGNED_LOADER" "$LOADER"

echo "[secureboot-enroll] done"
echo "[secureboot-enroll]   signed loader: $SIGNED_LOADER"
echo "[secureboot-enroll]   variable store: $VARS_OUT"
echo "[secureboot-enroll]   keys: $KEY_DIR (keep the private keys offline)"
echo "[secureboot-enroll] boot it with:"
echo "[secureboot-enroll]   qemu-system-x86_64 -machine q35,accel=tcg -m 128M \\"
echo "[secureboot-enroll]     -drive if=pflash,format=raw,unit=0,readonly=on,file=$OVMF_CODE \\"
echo "[secureboot-enroll]     -drive if=pflash,format=raw,unit=1,file=$VARS_OUT \\"
echo "[secureboot-enroll]     -drive if=none,id=uefi,format=raw,file=<image with the signed loader> \\"
echo "[secureboot-enroll]     -device qemu-xhci -device usb-storage,drive=uefi,bootindex=1 \\"
echo "[secureboot-enroll]     -display none -serial file:serial.log -monitor none"
