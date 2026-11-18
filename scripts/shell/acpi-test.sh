#!/usr/bin/env bash
# Host-side ACPI fixture test. Compiles the kernel ACPI parser against synthetic
# RSDP/RSDT/XSDT/MADT/TPM2/HPET tables and requires malformed tables to be
# rejected with a diagnostic instead of hanging or reading past bounds.
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
build_dir="${BUILD_DIR:-build}"
if [[ "$build_dir" != /* ]]; then build_dir="$repo_root/$build_dir"; fi
cc="${CC:-cc}"
test_dir="$build_dir/tests"
binary="$test_dir/acpi_test"

mkdir -p "$test_dir"
echo "[acpi-test] Compiling host fixture test"
"$cc" -std=gnu11 -Wall -Wextra -Werror -Wno-address-of-packed-member \
  -g -O1 \
  -I"$repo_root/tests/acpi/stubs" \
  -I"$repo_root/kernel/include" \
  "$repo_root/tests/acpi/acpi_test.c" \
  "$repo_root/kernel/drivers/acpi.c" \
  -o "$binary"

echo "[acpi-test] Running fixture test"
"$binary"
