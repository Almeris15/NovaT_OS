#!/usr/bin/env bash
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
build_dir="${BUILD_DIR:-build}"
if [[ "$build_dir" != /* ]]; then build_dir="$repo_root/$build_dir"; fi
img_path="${OS_IMG:-$build_dir/os.img}"
if [[ "$img_path" != /* ]]; then img_path="$repo_root/$img_path"; fi
log_dir="$build_dir/log"
serial_log="$log_dir/serial.log"
qemu_log="$log_dir/qemu-smoke.log"
qemu_cmd="${QEMU:-qemu-system-x86_64}"
timeout_seconds="${SMOKE_TIMEOUT_SECONDS:-60}"
memory_size="${SMOKE_MEMORY:-128M}"
require_usermode="${REQUIRE_USERMODE:-0}"
require_u0="${REQUIRE_U0:-0}"
qemu_pid=""
monitor_port=4444

if [[ ! "$timeout_seconds" =~ ^[1-9][0-9]*$ ]]; then
  echo "[smoke-test] Invalid SMOKE_TIMEOUT_SECONDS: $timeout_seconds" >&2
  exit 2
fi
if [[ ! "$memory_size" =~ ^[1-9][0-9]*[KMG]$ ]]; then
  echo "[smoke-test] Invalid SMOKE_MEMORY: $memory_size" >&2
  exit 2
fi
if [[ "$require_usermode" != 0 && "$require_usermode" != 1 ]]; then
  echo "[smoke-test] Invalid REQUIRE_USERMODE: $require_usermode" >&2
  exit 2
fi
if [[ "$require_u0" != 0 && "$require_u0" != 1 ]]; then
  echo "[smoke-test] Invalid REQUIRE_U0: $require_u0" >&2
  exit 2
fi
want_u0=0
if [[ "$require_usermode" == 1 || "$require_u0" == 1 ]]; then want_u0=1; fi
if [[ ! -f "$img_path" ]]; then
  echo "[smoke-test] OS image not found: $img_path" >&2
  exit 2
fi
if [[ ! -x "$qemu_cmd" ]] && ! command -v "$qemu_cmd" >/dev/null 2>&1; then
  echo "[smoke-test] QEMU executable not found: $qemu_cmd" >&2
  exit 2
fi

mkdir -p "$log_dir"
: > "$serial_log"
{
  echo "Profile: SeaBIOS, pc, TCG, qemu64, $memory_size RAM, IDE raw disk"
  "$qemu_cmd" --version | head -n 1
  echo "Command: $qemu_cmd -machine pc -accel tcg -cpu qemu64 -drive if=ide,media=disk,format=raw,file=$img_path -boot c -m $memory_size -display none -monitor none -serial file:$serial_log -no-reboot"
} > "$qemu_log"

cleanup() {
  if [[ -n "$qemu_pid" ]] && kill -0 "$qemu_pid" 2>/dev/null; then
    kill "$qemu_pid" 2>/dev/null || true
    wait "$qemu_pid" 2>/dev/null || true
  fi
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

"$qemu_cmd" \
  -machine pc \
  -accel tcg \
  -cpu qemu64 \
  -drive "if=ide,media=disk,format=raw,file=$img_path" \
  -boot c -m "$memory_size" \
  -display none -monitor "tcp:127.0.0.1:$monitor_port,server=on,wait=off" \
  -serial "file:$serial_log" \
  -no-reboot >> "$qemu_log" 2>&1 &
qemu_pid=$!

deadline=$((SECONDS + timeout_seconds))

# Required markers that must ALL appear for smoke-test to pass
declare -a required_markers=(
  '[SHELL] ready'
  '[FB] console ready'
  '[SIGNAL] Initializing signal subsystem'
  '[COW] Copy-on-Write subsystem initialized'
  '[KGDB] GDB stub initialized'
  '[INIT] devfs_init done'
  '[INIT] memfs_register_vfs'
  '[INIT] btrfs_init done'
  '[INIT] vfs_init done'
  '[INIT] syscall_init done'
)
required_markers+=('[userbin] archive ready count=')
declare -a failure_markers=()
if [[ "$want_u0" == 1 ]]; then
  required_markers+=('[U0] packaged argv/env launch')
  required_markers+=('[U0] argv alpha beta PASSED')
  required_markers+=('[U0] env PATH=/bin PASSED')
  required_markers+=('[U0] env USER=root PASSED')
  required_markers+=('[U0] PASS')
  # A rejected ELF must leave the kernel and the shell alive.
  required_markers+=('[ELF] Invalid program size for /mem/broken')
  required_markers+=('exec: failed to load program')
  if [[ "$require_u0" == 1 && "$require_usermode" != 1 ]]; then
    # `make u0-test` launches the packaged binary by bare name so the gate
    # covers shell PATH resolution as well as argv/env forwarding.
    required_markers+=('[U0] bare-name PATH resolution PASSED')
  fi
  failure_markers+=('[U0] argv FAILED')
  failure_markers+=('[U0] env PATH FAILED')
  failure_markers+=('[U0] env USER FAILED')
  failure_markers+=('[U0] FAIL')
fi
if [[ "$require_usermode" == 1 ]]; then
  required_markers+=('Hello from user mode!')
  required_markers+=('[CHILD] CoW write completed')
  required_markers+=('[FORK] Child exit status verified')
  required_markers+=('[FORK] CoW test PASSED: parent data unchanged')
  required_markers+=('[FORK] Address-space teardown stress PASSED')
  required_markers+=('[FORK] Orphan child reaping exercised')
  required_markers+=('[VFS] fstat unlink stability PASSED')
  required_markers+=('[TASK] reaped orphan')
  required_markers+=('[PAGING] Guard page rejection PASSED')
  required_markers+=('[MMAP] Six-argument mapping and release PASSED')
  if [[ "$require_usermode" == 1 ]]; then
    required_markers+=('[MMAP] Repeated teardown frame accounting PASSED')
    required_markers+=('[MMAP] Partial munmap range PASSED')
    required_markers+=('[VMA] Grow-down mapping PASSED')
    required_markers+=('[VMA] Partial mprotect split PASSED')
    required_markers+=('[VMA] File-backed MAP_PRIVATE PASSED')
    required_markers+=('[SYS] ioctl and access validation PASSED')
    required_markers+=('[SYS] futex and madvise validation PASSED')
    required_markers+=('[SYS] lseek fsync dup validation PASSED')
    required_markers+=('[SYS] setpgid validation PASSED')
    required_markers+=('[DEV] Device and VFS edge cases PASSED')
  fi
  required_markers+=('[VMM] CoW fault handled')
  required_markers+=('[PAGING] Demand paging test PASSED')
  required_markers+=('[PAGING] Persistence test PASSED')
  required_markers+=('[PIPE] Child wrote payload')
  required_markers+=('[PIPE] Parent received child payload')
  required_markers+=('[SIGNAL] Handler ran at CPL3')
  required_markers+=('[SIGNAL] Self-delivery PASSED')
  required_markers+=('[TEST] All user-mode tests PASSED')
  required_markers+=('[VMM] Demand-paged user stack page')
  required_markers+=('[SYSCALL] Task')
  failure_markers+=('[FORK] fork() failed')
  failure_markers+=('[FORK] Child exit status FAILED')
  failure_markers+=('[FORK] CoW test FAILED')
  failure_markers+=('[PAGING] Demand paging test FAILED')
  failure_markers+=('[PAGING] Persistence test FAILED')
  failure_markers+=('[PIPE] Pipe creation FAILED')
  failure_markers+=('[PIPE] fork() FAILED')
  failure_markers+=('[PIPE] Child exit FAILED')
  failure_markers+=('[PIPE] Read length FAILED')
  failure_markers+=('[PIPE] Payload mismatch FAILED')
  failure_markers+=('[PIPE] Close FAILED')
  failure_markers+=('[SIGNAL] Handler ran at wrong privilege level')
  failure_markers+=('[SIGNAL] Registration or send FAILED')
  failure_markers+=('[SIGNAL] Self-delivery FAILED')
  failure_markers+=('[FORK] Address-space teardown stress FAILED')
  failure_markers+=('[PAGING] Guard page test FAILED')
  failure_markers+=('[MMAP] Allocation or zero-fill FAILED')
  failure_markers+=('[MMAP] Mapping or release FAILED')
  failure_markers+=('[MMAP] File arguments were not rejected')
  failure_markers+=('[VMA] Grow-down setup FAILED')
  failure_markers+=('[VMA] Grow-down extension FAILED')
  failure_markers+=('[VMA] Protect split FAILED')
  failure_markers+=('[VMA] Protect split fault FAILED')
  failure_markers+=('[VMA] File-backed MAP_PRIVATE FAILED')
  failure_markers+=('[VMA] Private mapping wrote back FAILED')
  failure_markers+=('[SYS] ioctl validation FAILED')
  failure_markers+=('[SYS] ioctl tty validation FAILED')
  failure_markers+=('[SYS] access validation FAILED')
  failure_markers+=('[SYS] access execute validation FAILED')
  failure_markers+=('[SYS] futex validation FAILED')
  failure_markers+=('[SYS] madvise validation FAILED')
  failure_markers+=('[SYS] lseek or fsync validation FAILED')
  failure_markers+=('[SYS] dup validation FAILED')
  failure_markers+=('[SYS] descriptor close validation FAILED')
  failure_markers+=('[SYS] device lseek validation FAILED')
  failure_markers+=('[SYS] setpgid validation FAILED')
  failure_markers+=('[SYS] setpgid sync pipe FAILED')
  failure_markers+=('[SYS] setpgid child sync FAILED')
  failure_markers+=('[SYS] setpgid session validation FAILED')
  failure_markers+=('[SYS] setpgid child exit FAILED')
  failure_markers+=('[DEV] null device validation FAILED')
  failure_markers+=('[DEV] device access mode validation FAILED')
  failure_markers+=('[DEV] zero device read FAILED')
  failure_markers+=('[DEV] zero device data FAILED')
  failure_markers+=('[DEV] zero device close FAILED')
  failure_markers+=('[DEV] urandom device read FAILED')
  failure_markers+=('[DEV] random device read FAILED')
  failure_markers+=('[VFS] readdir mkdir FAILED')
  failure_markers+=('[VFS] open flag validation FAILED')
  failure_markers+=('[VFS] readdir capacity validation FAILED')
  failure_markers+=('[VFS] readdir empty validation FAILED')
fi

declare -a seen_markers=()
u0_injected=0
send_smoke_key() {
  printf 'sendkey %s\n' "$1" >&3
  sleep 0.12
}
send_smoke_text() {
  local text="$1" i ch key
  for (( i=0; i<${#text}; i++)); do
    ch="${text:i:1}"
    case "$ch" in
      [a-z0-9]) key="$ch" ;;
      '/') key='slash' ;;
      ' ') key='spc' ;;
      '-') key='minus' ;;
      '_') key='shift-minus' ;;
      *) key='' ;;
    esac
    [[ -n "$key" ]] && send_smoke_key "$key"
  done
  send_smoke_key ret
}
inject_u0_launch() {
  if exec 3<>"/dev/tcp/127.0.0.1/$monitor_port" 2>/dev/null; then
    # 1. Reject a zero-length ELF. The loader must fail and the shell must
    #    survive to process the launch below.
    send_smoke_text 'touch /mem/broken'
    sleep 0.5
    send_smoke_text 'exec /mem/broken'
    sleep 0.5
    # 2. Launch the packaged program with argv/env. `make u0-test` uses the
    #    bare name to cover PATH resolution; `make test` keeps /bin.
    if [[ "$require_u0" == 1 && "$require_usermode" != 1 ]]; then
      send_smoke_text 'exec u0test alpha beta bare'
    else
      send_smoke_text 'exec /bin/u0test alpha beta'
    fi
    exec 3>&- 2>/dev/null || true
  fi
}

check_marker() {
  local marker="$1"
  if grep -Fiq "$marker" "$serial_log" 2>/dev/null; then
    # Only record once
    for s in "${seen_markers[@]}"; do
      [[ "$s" == "$marker" ]] && return 0
    done
    seen_markers+=("$marker")
    return 0
  fi
  return 1
}

all_seen() {
  for m in "${required_markers[@]}"; do
    local found=0
    for s in "${seen_markers[@]}"; do
      [[ "$s" == "$m" ]] && found=1 && break
    done
    [[ $found -eq 1 ]] || return 1
  done
  return 0
}

pass_if_stable() {
  sleep 0.2
  if grep -Eiq 'panic|triple fault|fatal exception|===EXC_START===' "$serial_log" "$qemu_log"; then
    echo "[smoke-test] FAIL: panic or fatal exception detected." >&2
    exit 1
  fi
  process_state="$(ps -o stat= -p "$qemu_pid" 2>/dev/null || true)"
  if [[ -z "$process_state" || "$process_state" == Z* ]]; then
    echo "[smoke-test] FAIL: QEMU exited after required markers appeared." >&2
    exit 1
  fi

  echo "[smoke-test] PASS: all required subsystem and user-mode test markers observed."
  echo "  Markers observed:"
  for s in "${seen_markers[@]}"; do
    echo "    - $s"
  done
  echo "[smoke-test] QEMU profile and serial log: $qemu_log, $serial_log"
  exit 0
}

while (( SECONDS < deadline )); do
  # Check all markers each poll iteration
  for m in "${required_markers[@]}"; do
    check_marker "$m" || true
  done

  if [[ "$want_u0" == 1 && "$u0_injected" == 0 ]] &&
     grep -Fq '[shell] ready' "$serial_log" &&
     grep -Fq '[userbin] archive ready count=' "$serial_log"; then
    inject_u0_launch
    u0_injected=1
  fi

  # Fatal failure checks
  if grep -Eiq 'panic|triple fault|fatal exception|===EXC_START===' "$serial_log" "$qemu_log"; then
    echo "[smoke-test] FAIL: panic or fatal exception detected." >&2
    break
  fi
  for marker in "${failure_markers[@]}"; do
    if grep -Fq "$marker" "$serial_log"; then
      echo "[smoke-test] FAIL: user-mode test failure marker observed: $marker" >&2
      exit 1
    fi
  done

  if all_seen; then
    pass_if_stable
  fi

  process_state="$(ps -o stat= -p "$qemu_pid" 2>/dev/null || true)"
  if [[ -z "$process_state" || "$process_state" == Z* ]]; then
    wait "$qemu_pid" || true
    echo "[smoke-test] FAIL: QEMU exited before all markers observed." >&2
    break
  fi
  sleep 0.1
done

# Final check after loop
for m in "${required_markers[@]}"; do
  check_marker "$m" || true
done

if all_seen; then
  pass_if_stable
fi

if (( SECONDS >= deadline )); then
  echo "[smoke-test] FAIL: timed out after ${timeout_seconds}s waiting for all markers." >&2
fi

echo "---- Markers observed ----" >&2
for s in "${seen_markers[@]}"; do
  echo "  OK: $s" >&2
done
echo "---- Markers missing ----" >&2
for m in "${required_markers[@]}"; do
  found=0
  for s in "${seen_markers[@]}"; do
    [[ "$s" == "$m" ]] && found=1 && break
  done
  [[ $found -eq 0 ]] && echo "  MISSING: $m" >&2
done

echo "---- serial log: $serial_log ----" >&2
tail -n 100 "$serial_log" >&2 || true
echo "---- QEMU log: $qemu_log ----" >&2
tail -n 100 "$qemu_log" >&2 || true
exit 1
