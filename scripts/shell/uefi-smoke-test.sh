#!/usr/bin/env bash
set -euo pipefail

BUILD_DIR=${BUILD_DIR:-build}
OS_IMG=${OS_IMG:-"$BUILD_DIR/uefi.img"}
QEMU=${QEMU:-qemu-system-x86_64}
OVMF=${OVMF:-/usr/share/qemu/OVMF.fd}
SMOKE_TIMEOUT=${SMOKE_TIMEOUT:-60}
SMOKE_MEMORY=${SMOKE_MEMORY:-128M}
LOG_DIR="$BUILD_DIR/log"
SERIAL_LOG="$LOG_DIR/uefi-serial.log"
QEMU_LOG="$LOG_DIR/uefi-qemu.log"
QEMU_PID=

cleanup() {
    if [[ -n "$QEMU_PID" ]] && kill -0 "$QEMU_PID" 2>/dev/null; then
        kill "$QEMU_PID" 2>/dev/null || true
        wait "$QEMU_PID" 2>/dev/null || true
    fi
}
trap cleanup EXIT

mkdir -p "$LOG_DIR"
if [[ ! -f "$OS_IMG" ]]; then
    echo "[UEFI-TEST] ERROR: image not found: $OS_IMG" >&2
    exit 1
fi
if [[ ! -r "$OVMF" ]]; then
    echo "[UEFI-TEST] ERROR: OVMF firmware not readable: $OVMF" >&2
    exit 1
fi
if [[ ! "$SMOKE_MEMORY" =~ ^[1-9][0-9]*[KMG]$ ]]; then
    echo "[UEFI-TEST] ERROR: invalid SMOKE_MEMORY: $SMOKE_MEMORY" >&2
    exit 2
fi
if [[ ! "$SMOKE_TIMEOUT" =~ ^[1-9][0-9]*$ ]]; then
    echo "[UEFI-TEST] ERROR: invalid SMOKE_TIMEOUT: $SMOKE_TIMEOUT" >&2
    exit 2
fi

QEMU_VERSION=$("$QEMU" --version | head -n 1)
echo "[UEFI-TEST] QEMU: $QEMU_VERSION"
echo "[UEFI-TEST] OVMF: $OVMF"
echo "[UEFI-TEST] Image: $OS_IMG ($SMOKE_MEMORY RAM)"
: > "$SERIAL_LOG"
{
    echo "Profile: OVMF, pc, TCG, qemu64, $SMOKE_MEMORY RAM, USB storage"
    echo "OVMF: $OVMF"
    echo "Command: $QEMU -machine pc,accel=tcg -cpu qemu64 -m $SMOKE_MEMORY -bios $OVMF -drive if=none,id=uefi,format=raw,file=$OS_IMG -device qemu-xhci,id=xhci -device usb-storage,drive=uefi,bootindex=1 -display none -serial file:$SERIAL_LOG -monitor none -no-reboot"
    echo "$QEMU_VERSION"
} > "$QEMU_LOG"
"$QEMU" -machine pc,accel=tcg -cpu qemu64 -m "$SMOKE_MEMORY" -bios "$OVMF" \
    -drive if=none,id=uefi,format=raw,file="$OS_IMG" \
    -device qemu-xhci,id=xhci -device usb-storage,drive=uefi,bootindex=1 \
    -display none -serial "file:$SERIAL_LOG" -monitor none -no-reboot \
    >>"$QEMU_LOG" 2>&1 &
QEMU_PID=$!

deadline=$((SECONDS + SMOKE_TIMEOUT))
while (( SECONDS < deadline )); do
    if grep -Fq "[boot] Validated firmware memory map" "$SERIAL_LOG" &&
       grep -Fq "[fb] console ready" "$SERIAL_LOG" &&
       grep -Fq "[shell] ready" "$SERIAL_LOG"; then
        echo "[UEFI-TEST] PASS: firmware-map validation, framebuffer-console and shell-ready markers observed"
        exit 0
    fi
    if grep -Eiq "panic|fatal exception|triple fault" "$SERIAL_LOG"; then
        echo "[UEFI-TEST] ERROR: kernel reported a fatal condition" >&2
        cat "$SERIAL_LOG" >&2
        cat "$QEMU_LOG" >&2
        exit 1
    fi
    if grep -Eiq 'NovaT UEFI loader: (cannot|kernel|ExitBootServices)' "$QEMU_LOG" ||
       grep -Fq 'BdsDxe: failed to load Boot0001' "$QEMU_LOG"; then
        echo "[UEFI-TEST] ERROR: UEFI loader reported a boot failure" >&2
        tail -n 80 "$QEMU_LOG" >&2
        exit 1
    fi
    process_state=$(ps -o stat= -p "$QEMU_PID" 2>/dev/null || true)
    if [[ -z "$process_state" || "$process_state" == Z* ]]; then
        wait "$QEMU_PID" 2>/dev/null || true
        echo "[UEFI-TEST] ERROR: QEMU exited before the kernel was ready" >&2
        tail -n 80 "$SERIAL_LOG" >&2
        tail -n 80 "$QEMU_LOG" >&2
        exit 1
    fi
    sleep 1
done

echo "[UEFI-TEST] ERROR: timed out waiting for firmware-map and shell-ready markers" >&2
tail -n 80 "$SERIAL_LOG" >&2
tail -n 80 "$QEMU_LOG" >&2
exit 1
