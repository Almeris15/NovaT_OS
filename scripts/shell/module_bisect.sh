#!/usr/bin/env bash
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
build_dir="$repo_root/build"

QEMU_BIN="/usr/bin/qemu-system-x86_64"
QEMU_FLAGS_ARG="-cpu qemu64 -drive if=ide,media=disk,format=raw,file=$build_dir/os.img -boot c -m 128M"

LOG_SERIAL="$build_dir/log/serial_test.log"
LOG_QEMU="$build_dir/log/qemu_debug_test.log"

mkdir -p "$build_dir/log"

# Define groups of modules to test (space-separated, relative to kernel/)
groups=(
    "framebuffer.c debug.c"
    "ipc.c sync.c syscall.c usermode.c"
    "block.c elf.c crypto.c cow.c signal.c pipe.c"
    "drivers/ata.c fs/vfs.c fs/btrfs.c fs/btrfs_tree.c fs/devfs.c"
)

check_run() {
    # Run QEMU for a short period and capture serial output
    rm -f "$LOG_SERIAL" "$LOG_QEMU"
    echo "Running QEMU (timeout 6s)..."
    timeout 6s /usr/bin/env -i PATH=/usr/bin:/bin TERM="$TERM" "$QEMU_BIN" $QEMU_FLAGS_ARG -display none -serial file:"$LOG_SERIAL" -no-reboot -d int -D "$LOG_QEMU" || true

    # Inspect output
    if [ ! -f "$LOG_SERIAL" ]; then
        echo "No serial output captured"
        return 2
    fi

    if grep -q "*** KERNEL PANIC ***" "$LOG_SERIAL" || grep -q "EXC" "$LOG_SERIAL"; then
        echo "Crash detected (panic or exception)"
        return 1
    fi

    if grep -q "halting after front page" "$LOG_SERIAL" || grep -q "display_front_page done" "$LOG_SERIAL"; then
        echo "Kernel reached front page and halted (no crash)"
        return 0
    fi

    echo "No clear indicator; treat as unknown (possible hang)"
    return 2
}

# Test each group; if a group causes crash, test each file in the group
for idx in "${!groups[@]}"; do
    group="${groups[$idx]}"
    echo "\n=== Testing group $((idx+1)): $group ==="

    echo "Building with extra sources: $group"
    make clean || true
    if ! make MINIMAL=1 DEBUG=1 EXTRA_MINIMAL_SOURCES="$group" all 2>&1 | tee "$build_dir/log/build.log"; then
        echo "Build failed when adding group; skipping runtime test"
        continue
    fi

    check_run
    rc=$?
    if [ $rc -eq 0 ]; then
        echo "Group $((idx+1)) OK (no crash)"
        continue
    elif [ $rc -eq 1 ]; then
        echo "Group $((idx+1)) causes crash — narrowing down"
        # Split group into individual files
        for file in $group; do
            echo "-- Testing single file: $file"
            make clean || true
            if ! make MINIMAL=1 DEBUG=1 EXTRA_MINIMAL_SOURCES="$file" all 2>&1 | tee "$build_dir/log/build.log"; then
                echo "   Build failed when adding $file — likely missing dependencies"
                continue
            fi
            check_run
            r2=$?
            if [ $r2 -eq 1 ]; then
                echo "   -> File $file reproduces the crash"
            elif [ $r2 -eq 0 ]; then
                echo "   -> File $file OK (no crash)"
            else
                echo "   -> File $file unknown (hang or no output)"
            fi
        done
    else
        echo "Group $((idx+1)) produced unknown result (hang/no output)"
    fi
done

echo "\nBisect completed. Check $LOG_SERIAL and $LOG_QEMU for details."
