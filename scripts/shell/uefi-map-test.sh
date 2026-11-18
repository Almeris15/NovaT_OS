#!/usr/bin/env bash
set -euo pipefail

# Boots fault-injected UEFI loader images. Cases 1 and 2 must be rejected with
# the expected message; case 3 mutates the firmware memory map and must recover
# through the ExitBootServices retry path and reach the shell. The images are
# produced by `make uefi-map-test`.

BUILD_DIR=${BUILD_DIR:-build}
QEMU=${QEMU:-qemu-system-x86_64}
OVMF=${OVMF:-/usr/share/qemu/OVMF.fd}
SMOKE_MEMORY=${SMOKE_MEMORY:-128M}
CASE_TIMEOUT=${CASE_TIMEOUT:-60}
LOG_DIR="$BUILD_DIR/log"
QEMU_PID=

cleanup() {
    if [[ -n "$QEMU_PID" ]] && kill -0 "$QEMU_PID" 2>/dev/null; then
        kill "$QEMU_PID" 2>/dev/null || true
        wait "$QEMU_PID" 2>/dev/null || true
    fi
}
trap cleanup EXIT

if [[ ! -r "$OVMF" ]]; then
    echo "[UEFI-MAP-TEST] ERROR: OVMF firmware not readable: $OVMF" >&2
    exit 1
fi
if [[ ! "$SMOKE_MEMORY" =~ ^[1-9][0-9]*[KMG]$ ]]; then
    echo "[UEFI-MAP-TEST] ERROR: invalid SMOKE_MEMORY: $SMOKE_MEMORY" >&2
    exit 2
fi

mkdir -p "$LOG_DIR"

run_case() {
    local name="$1"
    local image="$2"
    local expected="$3"
    local serial_log="$LOG_DIR/uefi-mapfault-$name.serial.log"
    local qemu_log="$LOG_DIR/uefi-mapfault-$name.qemu.log"

    if [[ ! -f "$image" ]]; then
        echo "[UEFI-MAP-TEST] ERROR: image not found: $image" >&2
        return 1
    fi

    : > "$serial_log"
    "$QEMU" -machine pc,accel=tcg -cpu qemu64 -m "$SMOKE_MEMORY" -bios "$OVMF" \
        -drive if=none,id=uefi,format=raw,file="$image" \
        -device qemu-xhci,id=xhci -device usb-storage,drive=uefi,bootindex=1 \
        -display none -serial "file:$serial_log" -monitor none -no-reboot \
        >"$qemu_log" 2>&1 &
    QEMU_PID=$!

    local deadline=$((SECONDS + CASE_TIMEOUT))
    while (( SECONDS < deadline )); do
        if grep -Fq "$expected" "$serial_log" 2>/dev/null ||
           grep -Fq "$expected" "$qemu_log" 2>/dev/null; then
            kill "$QEMU_PID" 2>/dev/null || true
            wait "$QEMU_PID" 2>/dev/null || true
            QEMU_PID=
            echo "[UEFI-MAP-TEST] PASS: $name rejected with '$expected'."
            return 0
        fi
        local state
        state="$(ps -o stat= -p "$QEMU_PID" 2>/dev/null || true)"
        if [[ -z "$state" || "$state" == Z* ]]; then
            wait "$QEMU_PID" 2>/dev/null || true
            QEMU_PID=
            break
        fi
        sleep 0.1
    done

    echo "[UEFI-MAP-TEST] FAIL: $name did not report '$expected'." >&2
    tail -n 40 "$serial_log" >&2 || true
    tail -n 40 "$qemu_log" >&2 || true
    return 1
}

echo "[UEFI-MAP-TEST] QEMU: $("$QEMU" --version | head -n 1)"
echo "[UEFI-MAP-TEST] OVMF: $OVMF"

# Boots a loader variant that repairs the injected problem instead of rejecting
# it. The boot only passes once both the injection marker and the shell-ready
# marker appear in the same log.
run_recovery_case() {
    local name="$1"
    local image="$2"
    local injection="$3"
    local serial_log="$LOG_DIR/uefi-mapfault-$name.serial.log"
    local qemu_log="$LOG_DIR/uefi-mapfault-$name.qemu.log"

    if [[ ! -f "$image" ]]; then
        echo "[UEFI-MAP-TEST] ERROR: image not found: $image" >&2
        return 1
    fi

    : > "$serial_log"
    "$QEMU" -machine pc,accel=tcg -cpu qemu64 -m "$SMOKE_MEMORY" -bios "$OVMF" \
        -drive if=none,id=uefi,format=raw,file="$image" \
        -device qemu-xhci,id=xhci -device usb-storage,drive=uefi,bootindex=1 \
        -display none -serial "file:$serial_log" -monitor none -no-reboot \
        >"$qemu_log" 2>&1 &
    QEMU_PID=$!

    local deadline=$((SECONDS + CASE_TIMEOUT))
    while (( SECONDS < deadline )); do
        if grep -Fq "$injection" "$serial_log" 2>/dev/null &&
           grep -Fq "[shell] ready" "$serial_log" 2>/dev/null; then
            kill "$QEMU_PID" 2>/dev/null || true
            wait "$QEMU_PID" 2>/dev/null || true
            QEMU_PID=
            echo "[UEFI-MAP-TEST] PASS: $name recovered after '$injection'."
            return 0
        fi
        local state
        state="$(ps -o stat= -p "$QEMU_PID" 2>/dev/null || true)"
        if [[ -z "$state" || "$state" == Z* ]]; then
            wait "$QEMU_PID" 2>/dev/null || true
            QEMU_PID=
            break
        fi
        sleep 0.1
    done

    echo "[UEFI-MAP-TEST] FAIL: $name did not recover after '$injection'." >&2
    tail -n 40 "$serial_log" >&2 || true
    tail -n 40 "$qemu_log" >&2 || true
    return 1
}

failures=0
run_case malformed-map "$BUILD_DIR/os-uefi-mapfault-1.img" \
    "firmware memory map is malformed" || failures=1
run_case uncovered-kernel "$BUILD_DIR/os-uefi-mapfault-2.img" \
    "kernel range is not covered by the memory map" || failures=1
run_recovery_case map-mutation "$BUILD_DIR/os-uefi-mapfault-3.img" \
    "memory map mutated before ExitBootServices" || failures=1

if (( failures != 0 )); then
    echo "[UEFI-MAP-TEST] One or more UEFI map-injection cases failed." >&2
    exit 1
fi

echo "[UEFI-MAP-TEST] All UEFI map-injection cases passed."
