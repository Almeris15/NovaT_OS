#!/usr/bin/env bash
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
elf="$repo_root/build/kernel.elf"
log="$repo_root/build/log/gdb_probe.log"

if [[ ! -f "$elf" ]]; then
  echo "[gdb-probe] Kernel ELF not found: $elf" >&2
  exit 2
fi

mkdir -p "$(dirname "$log")"
: > "$log"

echo "[gdb-probe] Starting gdb probe (timeout 20s). Output -> $log"

# Run gdb in batch mode with a timeout so this script never blocks forever.
if timeout 20s gdb --batch --quiet \
  -ex "set auto-load safe-path /" \
  -ex "set architecture i386:x86-64" \
  -ex "file $elf" \
  -ex "set pagination off" \
  -ex "target remote :1234" \
  -ex "set breakpoint pending on" \
  -ex "break scheduler_start" \
  -ex "break scheduler_bootstrap" \
  -ex "continue" \
  -ex "printf \"---- GDB BREAKPOINT HIT ----\\n\"" \
  -ex "info registers" \
  -ex "bt full" \
  -ex "thread apply all bt" \
  -ex "x/24gx \$rsp" \
  > "$log" 2>&1 ; then
    echo "[gdb-probe] gdb completed; output -> $log"
else
    echo "[gdb-probe] gdb failed or timed out; appending serial fallback to $log"
    echo "" >> "$log"
    echo "---- SERIAL FALLBACK (tail of build/log/serial.log) ----" >> "$log"
    tail -n 400 "$repo_root/build/log/serial.log" >> "$log" 2>/dev/null || true
    echo "[gdb-probe] Done with fallback. See $log"
fi
