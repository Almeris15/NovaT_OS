#!/usr/bin/env bash
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
build_dir="${BUILD_DIR:-build}"
if [[ "$build_dir" != /* ]]; then build_dir="$repo_root/$build_dir"; fi
img_path="${OS_IMG:-$build_dir/os.img}"
if [[ "$img_path" != /* ]]; then img_path="$repo_root/$img_path"; fi
log_dir="$build_dir/log"
qemu_log="$log_dir/qemu.log"
serial_log="$log_dir/serial.log"
pid_file="$build_dir/qemu.pid"

mkdir -p "$log_dir"

if [[ ! -f "$img_path" ]]; then
  echo "[run] Image not found: $img_path"
  echo "[run] Run 'make' first."
  exit 1
fi

qemu_cmd="${QEMU:-}"
if [[ -z "$qemu_cmd" && -x "$repo_root/../qemu/build/qemu-system-x86_64" ]]; then
  qemu_cmd="$repo_root/../qemu/build/qemu-system-x86_64"
elif [[ -z "$qemu_cmd" ]] && command -v qemu-system-x86_64 >/dev/null 2>&1; then
  qemu_cmd="qemu-system-x86_64"
elif [[ -z "$qemu_cmd" ]] && command -v qemu-system-i386 >/dev/null 2>&1; then
  qemu_cmd="qemu-system-i386"
  echo "[run] Warning: using qemu-system-i386; 64-bit features may be limited."
elif [[ -z "$qemu_cmd" ]]; then
  echo "[run] QEMU not found. Install qemu-system-x86_64."
  exit 1
fi

echo "[run] Launching QEMU ($qemu_cmd) with 64-bit CPU support..."
if [[ ! -x "$qemu_cmd" ]] && ! command -v "$qemu_cmd" >/dev/null 2>&1; then
  echo "[run] QEMU executable not found: $qemu_cmd" >&2
  exit 1
fi

display_args=(-display gtk)
display_help="$("$qemu_cmd" -display help 2>&1)"
if [[ -z "${DISPLAY:-}" && -z "${WAYLAND_DISPLAY:-}" ]] || ! grep -qw gtk <<< "$display_help"; then
  display_args=(-display none)
  echo "[run] Using headless display (QEMU GTK backend unavailable or no desktop)."
fi

"$qemu_cmd" \
  -cpu qemu64 \
  -drive "if=ide,media=disk,format=raw,file=$img_path" \
  -boot c -m 128M \
  "${display_args[@]}" \
  -serial "file:$serial_log" \
  -no-reboot >"$qemu_log" 2>&1 &
qemu_pid=$!
printf '%s\n' "$qemu_pid" > "$pid_file"

sleep 1
if ! kill -0 "$qemu_pid" 2>/dev/null; then
  set +e
  wait "$qemu_pid"
  qemu_status=$?
  set -e
  cat "$qemu_log" >&2
  exit "$qemu_status"
fi

echo "[run] QEMU running (PID $qemu_pid)."
echo "[run] Serial output: $serial_log"
echo "[run] QEMU output: $qemu_log"
echo "[run] To exit: kill $qemu_pid"