#!/usr/bin/env bash
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
build_dir="$repo_root/build"

QEMU_BIN="/usr/bin/qemu-system-x86_64"
QEMU_FLAGS_ARG="-cpu qemu64 -drive if=ide,media=disk,format=raw,file=$build_dir/os.img -boot c -m 128M"

LOG_SERIAL="$build_dir/log/serial_remove_bisect.log"
LOG_QEMU="$build_dir/log/qemu_remove_bisect.log"
LOG_BUILD="$build_dir/log/build_remove_bisect.log"

mkdir -p "$build_dir/log"

# How long to let QEMU run for each test (seconds)
TIMEOUT=${TIMEOUT:-10}

# Full set of optional modules to consider (relative to kernel/)
# This list is taken from the top-level Makefile full C_SOURCES
candidates=(
  framebuffer.c
  debug.c
  timer.c
  heap.c
  keyboard.c
  task.c
  ipc.c
  sync.c
  serial.c
  syscall.c
  vmm.c
  usermode.c
  pic.c
  string.c
  block.c
  elf.c
  shell.c
  crypto.c
  cow.c
  signal.c
  pipe.c
  drivers/ata.c
  fs/vfs.c
  fs/btrfs.c
  fs/btrfs_tree.c
  fs/devfs.c
)

# Base required sources that must always be present
base_sources=(
  kernel.c
  console.c
  panic.c
  gdt.c
  idt.c
  paging.c
  tss.c
)

# Helper: assemble a C_SOURCES list excluding removed modules
make_c_sources() {
  removed_list=("$@")
  out=()
  # start with base
  for s in "${base_sources[@]}"; do out+=("$s"); done
  # add candidates except removed
  for s in "${candidates[@]}"; do
    skip=0
    for r in "${removed_list[@]}"; do
      if [[ "$s" == "$r" ]]; then skip=1; break; fi
    done
    if [[ $skip -eq 0 ]]; then out+=("$s"); fi
  done
  printf "%s " "${out[@]}"
}

# Build using an override Makefile that sets C_SOURCES
build_with_removed() {
  removed_list=("$@")
  local override_makefile="$build_dir/Makefile.remove"
  echo "# Auto-generated override Makefile for bisect" > "$override_makefile"
  echo "include $(pwd)/Makefile" >> "$override_makefile"
  csrc=$(make_c_sources "${removed_list[@]}")
  echo "# Override C_SOURCES to exclude removed modules" >> "$override_makefile"
  echo "C_SOURCES := $csrc" >> "$override_makefile"
  echo "Building with removed=(${removed_list[*]})..." | tee "$LOG_BUILD"
  if ! make -f "$override_makefile" DEBUG=1 all 2>&1 | tee -a "$LOG_BUILD"; then
    echo "Build failed when removing modules: ${removed_list[*]}" | tee -a "$LOG_BUILD"
    return 2
  fi
  return 0
}

# Run QEMU briefly and inspect serial log for panic/exception
check_run() {
  rm -f "$LOG_SERIAL" "$LOG_QEMU"
  echo "Running QEMU (timeout ${TIMEOUT}s)..."
  timeout ${TIMEOUT}s /usr/bin/env -i PATH=/usr/bin:/bin TERM="$TERM" "$QEMU_BIN" $QEMU_FLAGS_ARG -display none -serial file:"$LOG_SERIAL" -no-reboot -d int -D "$LOG_QEMU" || true

  if [ ! -f "$LOG_SERIAL" ]; then
    echo "No serial output captured"
    return 2
  fi
  # Look for panic/exception markers
  if grep -q "*** KERNEL PANIC ***" "$LOG_SERIAL" || grep -q "EXC" "$LOG_SERIAL" || grep -q "panic" -i "$LOG_SERIAL"; then
    echo "Crash detected (panic/exception)"
    return 1
  fi
  # Look for normal boot completion markers
  if grep -q "display_front_page done" "$LOG_SERIAL" || grep -q "halting after front page" "$LOG_SERIAL" || grep -q "Kernel loaded" "$LOG_SERIAL" || grep -q "kmain_init: start" "$LOG_SERIAL"; then
    echo "Kernel reached front page (no crash)"
    return 0
  fi
  # No clear indicator; save last lines for debugging and return unknown
  echo "No clear indicator; dumping tail of serial log for debugging:" | tee -a "$LOG_BUILD"
  echo "---- serial tail ----" | tee -a "$LOG_BUILD"
  tail -n 80 "$LOG_SERIAL" | tee -a "$LOG_BUILD"
  echo "---- end serial tail ----" | tee -a "$LOG_BUILD"
  return 2
}

# Remove-based bisect: start with no removed (full build). Expect initial_crash=1 if full build crashes.
removed=()
# First, build full set (removed empty)
if ! build_with_removed "${removed[@]}"; then
  echo "Initial full build failed; aborting"; exit 1
fi
check_run
initial_rc=$?
if [ $initial_rc -eq 0 ]; then
  echo "Initial full build did NOT crash. Remove-based bisect needs a reproducible crash. Exiting."; exit 0
elif [ $initial_rc -eq 2 ]; then
  echo "Initial run produced no clear result. Exiting."; exit 1
fi

# Now binary-search within candidates to find minimal culprit set
low=0
high=${#candidates[@]}
current_removed=()

while [ $low -lt $high ]; do
  mid=$(((low+high+1)/2))
  # build a test removed set = candidates[low:mid]
  test_removed=( )
  for ((i=low;i<mid;i++)); do test_removed+=("${candidates[i]}"); done

  echo "Testing by removing group indices [$low,$((mid-1))] -> ${test_removed[*]}"
  if ! build_with_removed "${test_removed[@]}"; then
    echo "Build failed when removing group; skipping this split"
    # If build fails, we can't reason; just shrink range conservatively
    high=$((mid-1))
    continue
  fi
  check_run
  rc=$?
  if [ $rc -eq 0 ]; then
    # Crash disappeared when removing this group => culprit is in this group
    echo "Crash disappears when removing group; narrowing into this subgroup"
    # set candidates = subgroup, reset low/high
    new_candidates=()
    for ((i=low;i<mid;i++)); do new_candidates+=("${candidates[i]}"); done
    candidates=("${new_candidates[@]}")
    low=0
    high=${#candidates[@]}
  elif [ $rc -eq 1 ]; then
    # Crash persists when removing this group => culprit is outside removed group
    echo "Crash persists when removing group; removing these is not causing fix. Narrowing to remaining set."
    # Remove tested range from consideration: keep candidates[mid:high]
    new_candidates=()
    for ((i=mid;i<high;i++)); do new_candidates+=("${candidates[i]}"); done
    candidates=("${new_candidates[@]}")
    low=0
    high=${#candidates[@]}
  else
    echo "Unknown result; stopping"
    exit 1
  fi
  if [ ${#candidates[@]} -le 1 ]; then break; fi
done

echo "Bisect result: candidate modules left: ${candidates[*]}"

echo "Done. Inspect logs: $LOG_SERIAL, $LOG_QEMU, $LOG_BUILD"
