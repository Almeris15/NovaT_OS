#!/bin/sh
# Build musl libc.a for NovaT_OS (static-only phase 1).
# Usage: sh build-musl.sh [srcdir] [sysroot]
# Env: CROSS_COMPILE=/path/to/cross (same convention as toolchain.mk),
#      CC override, MUSL_VERSION.
set -eu
SCRIPT_DIR="$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)"
SRC="${1:-$SCRIPT_DIR/third_party/musl}"
SYSROOT="${2:-$SCRIPT_DIR/sysroot}"
JOBS="${JOBS:-$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)}"

if [ ! -x "$SRC/configure" ]; then
  echo "[musl] source missing at $SRC; run fetch-musl.sh first" >&2; exit 1
fi

# Resolve cross tools (mirror toolchain.mk detection order)
if [ -n "${CROSS_COMPILE:-}" ]; then
  CC="${CC:-$CROSS_COMPILE/bin/x86_64-elf-gcc}"
  AR="${AR:-$CROSS_COMPILE/bin/x86_64-elf-ar}"
  RANLIB="${RANLIB:-$CROSS_COMPILE/bin/x86_64-elf-ranlib}"
else
  CC="${CC:-x86_64-elf-gcc}"
  AR="${AR:-x86_64-elf-ar}"
  RANLIB="${RANLIB:-x86_64-elf-ranlib}"
fi
# Fall back to x86_64-linux- prefix if -elf- tools are absent
if ! command -v "$CC" >/dev/null 2>&1; then
  case "$CC" in
    *-elf-gcc) CC="$(echo "$CC" | sed 's/-elf-gcc/-linux-gcc/')" ;;
  esac
fi

echo "[musl] CC=$CC AR=$AR RANLIB=$RANLIB SYSROOT=$SYSROOT"

# Re-apply NovaT overlay (fetch script does it too; keep builds hermetic)
cp "$SCRIPT_DIR/syscall_arch.h" "$SRC/arch/x86_64/syscall_arch.h"

# musl does not know x86_64-novatos; configure as generic x86_64 and
# override CROSS_COMPILE so it uses our tools. Static-only, no shared.
cd "$SRC"
CC="$CC" AR="$AR" RANLIB="$RANLIB" \
CFLAGS="-m64 -mno-red-zone -Os -fno-unwind-tables -fno-asynchronous-unwind-tables" \
  ./configure --target=x86_64 \
    --prefix="$PWD/../sysroot" \
    --disable-shared --enable-static
make -j"$JOBS"
make install
cd - >/dev/null
echo "[musl] built: $SRC/../sysroot/lib/libc.a"
echo "[musl] compile hello: \$CC -static -nostdlib -Ttext=0x400000"
echo "  -I $SRC/../sysroot/include crt1.o hello_musl.o libc.a -o hello_musl"
