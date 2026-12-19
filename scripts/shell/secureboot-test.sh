#!/usr/bin/env bash
set -euo pipefail

# T0 Secure Boot gate.
#
# The signed image must boot, and the loader must refuse to hand off a kernel
# whose signature is missing, truncated, produced by another key, or does not
# cover the image on disk. Every negative case must fail with a loader
# diagnostic, not by hanging or by reaching the shell.

BUILD_DIR=${BUILD_DIR:-build}
OS_IMG=${OS_IMG:-"$BUILD_DIR/os-uefi.img"}
KERNEL_BIN=${KERNEL_BIN:-"$BUILD_DIR/kernel.bin"}
KERNEL_SIG=${KERNEL_SIG:-"$BUILD_DIR/kernel.sig"}
UEFI_APP=${UEFI_APP:-"$BUILD_DIR/EFI/BOOT/BOOTX64.EFI"}
SIGN_TOOL=${SIGN_TOOL:-scripts/python/novat-sign.py}
IMAGE_TOOL=${IMAGE_TOOL:-scripts/python/create-uefi-image.py}
SECUREBOOT_KEY=${SECUREBOOT_KEY:-tests/secureboot/keys/kernel-test.key}
QEMU=${QEMU:-qemu-system-x86_64}
OVMF=${OVMF:-/usr/share/qemu/OVMF.fd}
SMOKE_MEMORY=${SMOKE_MEMORY:-128M}
CASE_TIMEOUT=${CASE_TIMEOUT:-60}
LOG_DIR="$BUILD_DIR/log"
TEMP_DIR=""
QEMU_PID=

cleanup() {
    if [[ -n "$QEMU_PID" ]] && kill -0 "$QEMU_PID" 2>/dev/null; then
        kill "$QEMU_PID" 2>/dev/null || true
        wait "$QEMU_PID" 2>/dev/null || true
    fi
    if [[ -n "$TEMP_DIR" ]]; then
        rm -rf -- "$TEMP_DIR"
    fi
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

for required in "$OS_IMG" "$KERNEL_BIN" "$KERNEL_SIG" "$UEFI_APP" "$SIGN_TOOL" \
                "$IMAGE_TOOL" "$SECUREBOOT_KEY"; do
    if [[ ! -f "$required" ]]; then
        echo "[SECUREBOOT-TEST] ERROR: required file not found: $required" >&2
        exit 2
    fi
done
if [[ ! -r "$OVMF" ]]; then
    echo "[SECUREBOOT-TEST] ERROR: OVMF firmware not readable: $OVMF" >&2
    exit 2
fi
if [[ ! "$SMOKE_MEMORY" =~ ^[1-9][0-9]*[KMG]$ ]]; then
    echo "[SECUREBOOT-TEST] ERROR: invalid SMOKE_MEMORY: $SMOKE_MEMORY" >&2
    exit 2
fi

mkdir -p "$LOG_DIR"
TEMP_DIR="$(mktemp -d "$BUILD_DIR/secureboot-tests.XXXXXX")"

echo "[SECUREBOOT-TEST] QEMU: $("$QEMU" --version | head -n 1)"
echo "[SECUREBOOT-TEST] OVMF: $OVMF"
echo "[SECUREBOOT-TEST] Key:  $SECUREBOOT_KEY"

# ---------------------------------------------------------------------------
# Host-side check: the blob on disk must verify against the project key before
# anything is booted. This catches a stale or mismatched signature early.
# ---------------------------------------------------------------------------
python3 "$SIGN_TOOL" verify --key "$SECUREBOOT_KEY" --input "$KERNEL_BIN" \
    --sig "$KERNEL_SIG"
echo "[SECUREBOOT-TEST] PASS: host-side signature verification"

boot_image() {
    local name="$1"
    local image="$2"
    local serial_log="$LOG_DIR/secureboot-$name.serial.log"
    local qemu_log="$LOG_DIR/secureboot-$name.qemu.log"

    : > "$serial_log"
    "$QEMU" -machine pc,accel=tcg -cpu qemu64 -m "$SMOKE_MEMORY" -bios "$OVMF" \
        -drive if=none,id=uefi,format=raw,file="$image" \
        -device qemu-xhci,id=xhci -device usb-storage,drive=uefi,bootindex=1 \
        -display none -serial "file:$serial_log" -monitor none -no-reboot \
        >"$qemu_log" 2>&1 &
    QEMU_PID=$!
}

stop_qemu() {
    if [[ -n "$QEMU_PID" ]] && kill -0 "$QEMU_PID" 2>/dev/null; then
        kill "$QEMU_PID" 2>/dev/null || true
        wait "$QEMU_PID" 2>/dev/null || true
    fi
    QEMU_PID=
}

# Positive case: the signed image reaches the shell and both the loader and the
# kernel report the verified signature.
run_acceptance() {
    local name="$1"
    local image="$2"
    local serial_log="$LOG_DIR/secureboot-$name.serial.log"
    local qemu_log="$LOG_DIR/secureboot-$name.qemu.log"

    boot_image "$name" "$image"
    local deadline=$((SECONDS + CASE_TIMEOUT))
    while (( SECONDS < deadline )); do
        if grep -Fq "NovaT UEFI loader: kernel signature verified" "$serial_log" 2>/dev/null &&
           grep -Fq "[boot] kernel signature=present" "$serial_log" 2>/dev/null &&
           grep -Fq "[shell] ready" "$serial_log" 2>/dev/null; then
            stop_qemu
            echo "[SECUREBOOT-TEST] PASS: $name booted with a verified kernel signature"
            return 0
        fi
        if grep -Eq "kernel signature (verification failed|is missing)" "$serial_log" 2>/dev/null; then
            stop_qemu
            echo "[SECUREBOOT-TEST] FAIL: $name was rejected: $(grep -Eo 'kernel signature.*' "$serial_log" | head -n 1)" >&2
            return 1
        fi
        local state
        state="$(ps -o stat= -p "$QEMU_PID" 2>/dev/null || true)"
        if [[ -z "$state" || "$state" == Z* ]]; then
            stop_qemu
            break
        fi
        sleep 0.2
    done

    stop_qemu
    echo "[SECUREBOOT-TEST] FAIL: $name did not reach the shell with a verified signature" >&2
    tail -n 40 "$serial_log" >&2 || true
    tail -n 40 "$qemu_log" >&2 || true
    return 1
}

# Negative case: the loader must reject the image with the expected diagnostic
# and must never reach the shell.
run_rejection() {
    local name="$1"
    local image="$2"
    local expected="$3"
    local serial_log="$LOG_DIR/secureboot-$name.serial.log"
    local qemu_log="$LOG_DIR/secureboot-$name.qemu.log"

    boot_image "$name" "$image"
    local deadline=$((SECONDS + CASE_TIMEOUT))
    while (( SECONDS < deadline )); do
        if grep -Fq "$expected" "$serial_log" 2>/dev/null; then
            local reached_shell=0
            grep -Fq "[shell] ready" "$serial_log" 2>/dev/null && reached_shell=1
            stop_qemu
            if (( reached_shell )); then
                echo "[SECUREBOOT-TEST] FAIL: $name reached the shell despite '$expected'" >&2
                return 1
            fi
            echo "[SECUREBOOT-TEST] PASS: $name rejected with '$expected'"
            return 0
        fi
        local state
        state="$(ps -o stat= -p "$QEMU_PID" 2>/dev/null || true)"
        if [[ -z "$state" || "$state" == Z* ]]; then
            stop_qemu
            break
        fi
        sleep 0.2
    done

    stop_qemu
    echo "[SECUREBOOT-TEST] FAIL: $name did not report '$expected'" >&2
    tail -n 40 "$serial_log" >&2 || true
    tail -n 40 "$qemu_log" >&2 || true
    return 1
}

make_image() {
    local output="$1"
    local kernel="$2"
    local signature="$3"
    python3 "$IMAGE_TOOL" "$UEFI_APP" "$kernel" "$signature" "$output" >/dev/null
}

failures=0

run_acceptance signed-kernel "$OS_IMG" || failures=1

# 1. Unsigned kernel: no signature file at all.
make_image "$TEMP_DIR/unsigned.img" "$KERNEL_BIN" -
run_rejection unsigned-kernel "$TEMP_DIR/unsigned.img" \
    "kernel signature is missing or unreadable" || failures=1

# 2. Truncated signature blob: present but the wrong size.
head -c 16 "$KERNEL_SIG" > "$TEMP_DIR/truncated.sig"
make_image "$TEMP_DIR/truncated.img" "$KERNEL_BIN" "$TEMP_DIR/truncated.sig"
run_rejection truncated-signature "$TEMP_DIR/truncated.img" \
    "kernel signature is missing or unreadable" || failures=1

# 3. Modified kernel: one byte flipped after signing. XOR the byte so the
# mutation changes the image even when it already contains 0xff.
cp "$KERNEL_BIN" "$TEMP_DIR/tampered.bin"
kernel_size="$(wc -c < "$TEMP_DIR/tampered.bin")"
python3 - "$TEMP_DIR/tampered.bin" "$((kernel_size / 2))" <<'PY'
import sys
path, offset = sys.argv[1], int(sys.argv[2])
with open(path, "r+b") as handle:
    handle.seek(offset)
    original = handle.read(1)
    handle.seek(offset)
    handle.write(bytes([original[0] ^ 0xFF]))
PY
make_image "$TEMP_DIR/tampered.img" "$TEMP_DIR/tampered.bin" "$KERNEL_SIG"
run_rejection modified-kernel "$TEMP_DIR/tampered.img" \
    "kernel signature verification failed" || failures=1

# 4. Signature produced by a different key (an attacker with their own key).
python3 "$SIGN_TOOL" keygen --out "$TEMP_DIR/other.key" >/dev/null
python3 "$SIGN_TOOL" sign --key "$TEMP_DIR/other.key" --input "$KERNEL_BIN" \
    --output "$TEMP_DIR/other.sig" >/dev/null
make_image "$TEMP_DIR/wrong-key.img" "$KERNEL_BIN" "$TEMP_DIR/other.sig"
run_rejection wrong-key "$TEMP_DIR/wrong-key.img" \
    "kernel signature verification failed" || failures=1

# ---------------------------------------------------------------------------
# Firmware-enforced stage: OVMF with Secure Boot in user mode and the project
# PK/KEK/db enrolled. Firmware must accept the signed loader and reject the
# unsigned one. Runs when the enrollment tooling and the secboot firmware are
# available; the loader-enforced cases above always run.
# ---------------------------------------------------------------------------
ENROLL_TOOL=${ENROLL_TOOL:-scripts/shell/enroll-ovmf-keys.sh}
OVMF_CODE_SB=${OVMF_CODE_SB:-/usr/share/OVMF/OVMF_CODE_4M.secboot.fd}
OVMF_VARS_SB=${OVMF_VARS_SB:-/usr/share/OVMF/OVMF_VARS_4M.fd}
FIRMWARE_ENFORCED=${SECUREBOOT_FIRMWARE_ENFORCED:-auto}

boot_image_pflash() {
    local name="$1"
    local image="$2"
    local vars="$3"
    local serial_log="$LOG_DIR/secureboot-$name.serial.log"
    local qemu_log="$LOG_DIR/secureboot-$name.qemu.log"

    : > "$serial_log"
    "$QEMU" -machine q35,accel=tcg -cpu qemu64 -m "$SMOKE_MEMORY" \
        -drive if=pflash,format=raw,unit=0,readonly=on,file="$OVMF_CODE_SB" \
        -drive if=pflash,format=raw,unit=1,file="$vars" \
        -drive if=none,id=uefi,format=raw,file="$image" \
        -device qemu-xhci,id=xhci -device usb-storage,drive=uefi,bootindex=1 \
        -display none -serial "file:$serial_log" -monitor none -no-reboot \
        >"$qemu_log" 2>&1 &
    QEMU_PID=$!
}

firmware_stage_available=1
if [[ "$FIRMWARE_ENFORCED" == "0" ]]; then
    firmware_stage_available=0
    echo "[SECUREBOOT-TEST] NOTE: firmware-enforced stage disabled by SECUREBOOT_FIRMWARE_ENFORCED=0"
fi
for tool in openssl sbsign virt-fw-vars; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        firmware_stage_available=0
        echo "[SECUREBOOT-TEST] NOTE: firmware-enforced stage skipped (missing $tool)"
    fi
done
for firmware in "$OVMF_CODE_SB" "$OVMF_VARS_SB"; do
    if [[ ! -r "$firmware" ]]; then
        firmware_stage_available=0
        echo "[SECUREBOOT-TEST] NOTE: firmware-enforced stage skipped (missing $firmware)"
    fi
done

if (( firmware_stage_available )); then
    fw_dir="$TEMP_DIR/firmware"
    KEY_DIR="$fw_dir/keys" OUT_DIR="$fw_dir" LOADER="$UEFI_APP" \
        bash "$ENROLL_TOOL" >/dev/null
    signed_loader="$fw_dir/BOOTX64.EFI"
    vars_store="$fw_dir/OVMF_VARS.secboot.fd"

    make_image_signed() {
        python3 "$IMAGE_TOOL" "$1" "$KERNEL_BIN" "$KERNEL_SIG" "$2" >/dev/null
    }
    make_image_signed "$signed_loader" "$TEMP_DIR/fw-signed.img"
    make_image_signed "$UEFI_APP" "$TEMP_DIR/fw-unsigned-loader.img"

    # Signed loader: firmware accepts it, our loader verifies the kernel.
    boot_image_pflash firmware-signed "$TEMP_DIR/fw-signed.img" "$vars_store"
    deadline=$((SECONDS + CASE_TIMEOUT))
    firmware_signed_ok=0
    while (( SECONDS < deadline )); do
        if grep -Fq "NovaT UEFI loader: kernel signature verified" \
                "$LOG_DIR/secureboot-firmware-signed.serial.log" 2>/dev/null &&
           grep -Fq "[shell] ready" "$LOG_DIR/secureboot-firmware-signed.serial.log" 2>/dev/null; then
            firmware_signed_ok=1
            break
        fi
        state="$(ps -o stat= -p "$QEMU_PID" 2>/dev/null || true)"
        if [[ -z "$state" || "$state" == Z* ]]; then break; fi
        sleep 0.2
    done
    stop_qemu
    if (( firmware_signed_ok )); then
        echo "[SECUREBOOT-TEST] PASS: firmware-signed loader booted with Secure Boot enforcing"
    else
        echo "[SECUREBOOT-TEST] FAIL: signed loader did not boot under Secure Boot" >&2
        tail -n 40 "$LOG_DIR/secureboot-firmware-signed.serial.log" >&2 || true
        failures=1
    fi

    # Unsigned loader: firmware must refuse to load it.
    boot_image_pflash firmware-unsigned-loader \
        "$TEMP_DIR/fw-unsigned-loader.img" "$vars_store"
    deadline=$((SECONDS + CASE_TIMEOUT))
    firmware_rejected=0
    while (( SECONDS < deadline )); do
        serial_log="$LOG_DIR/secureboot-firmware-unsigned-loader.serial.log"
        if grep -Eq "Access Denied|Security Violation" "$serial_log" 2>/dev/null; then
            firmware_rejected=1
            break
        fi
        if grep -Fq "[shell] ready" "$serial_log" 2>/dev/null; then
            break
        fi
        state="$(ps -o stat= -p "$QEMU_PID" 2>/dev/null || true)"
        if [[ -z "$state" || "$state" == Z* ]]; then break; fi
        sleep 0.2
    done
    stop_qemu
    if (( firmware_rejected )) &&
       ! grep -Fq "[shell] ready" \
           "$LOG_DIR/secureboot-firmware-unsigned-loader.serial.log" 2>/dev/null; then
        echo "[SECUREBOOT-TEST] PASS: unsigned loader rejected by firmware"
    else
        echo "[SECUREBOOT-TEST] FAIL: unsigned loader was not rejected by firmware" >&2
        tail -n 40 "$LOG_DIR/secureboot-firmware-unsigned-loader.serial.log" >&2 || true
        failures=1
    fi
fi

if (( failures != 0 )); then
    echo "[SECUREBOOT-TEST] One or more Secure Boot cases failed." >&2
    exit 1
fi

echo "[SECUREBOOT-TEST] All Secure Boot cases passed."
