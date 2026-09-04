#!/bin/sh
# Fetch + verify pinned musl source tarball.
# Usage: sh fetch-musl.sh [destdir]
# Requires: curl or wget, sha256sum.
set -eu
SCRIPT_DIR="$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)"
VERSION="${MUSL_VERSION:-1.2.5}"
EXPECT="${MUSL_SHA256:-09399c0f9d8e7d46d83a21fcba71d847f4b8d2090b21a3a004041638a99f585326}"
DEST="${1:-$SCRIPT_DIR/third_party/musl}"
URL="https://musl.libc.org/releases/musl-${VERSION}.tar.gz"

mkdir -p "$(dirname "$DEST")"
if [ ! -d "$DEST" ]; then
  TMP="$(dirname "$DEST")/musl-${VERSION}.tar.gz"
  if [ ! -f "$TMP" ]; then
    echo "[musl] downloading $URL"
    if command -v curl >/dev/null 2>&1; then
      curl -L -o "$TMP" "$URL"
    elif command -v wget >/dev/null 2>&1; then
      wget -O "$TMP" "$URL"
    else
      echo "need curl or wget" >&2; exit 1
    fi
  fi
  if command -v sha256sum >/dev/null 2>&1; then
    ACTUAL="$(sha256sum "$TMP" | cut -d' ' -f1)"
    if [ "$ACTUAL" != "$EXPECT" ]; then
      echo "[musl] SHA256 mismatch: got $ACTUAL want $EXPECT" >&2; exit 1
    fi
    echo "[musl] checksum ok"
  else
    echo "[musl] warning: sha256sum missing, skipping verify"
  fi
  tar -xzf "$TMP" -C "$(dirname "$DEST")"
  mv "$(dirname "$DEST")/musl-${VERSION}" "$DEST"
fi
echo "[musl] source ready at $DEST"
# Overlay NovaT syscall arch (idempotent)
cp "$SCRIPT_DIR/syscall_arch.h" "$DEST/arch/x86_64/syscall_arch.h"
echo "[musl] installed NovaT syscall_arch.h overlay"
