#!/usr/bin/env bash
set -euo pipefail

# NovaT_OS ISO Creation Script
# Creates a bootable ISO image for deployment

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd "$SCRIPT_DIR/../.." && pwd)"
BUILD_DIR="${BUILD_DIR:-$PROJECT_ROOT/build}"
if [[ "$BUILD_DIR" != /* ]]; then BUILD_DIR="$PROJECT_ROOT/$BUILD_DIR"; fi
ISO_DIR="$BUILD_DIR/iso"
ISO_OUTPUT="$BUILD_DIR/NovaT_OS.iso"

echo "[ISO] NovaT_OS ISO Creation"
echo "[ISO] ======================="

# Check if build exists
if [[ ! -f "$BUILD_DIR/os.img" ]]; then
    echo "[ISO] Error: OS image not found. Run 'make all' first."
    exit 1
fi

# Check for required tools
if ! command -v genisoimage >/dev/null 2>&1 && ! command -v mkisofs >/dev/null 2>&1; then
    echo "[ISO] Error: genisoimage or mkisofs required"
    echo "[ISO] Install with: sudo apt install genisoimage"
    exit 1
fi

# Use available ISO creation tool
ISO_TOOL=""
if command -v genisoimage >/dev/null 2>&1; then
    ISO_TOOL="genisoimage"
elif command -v mkisofs >/dev/null 2>&1; then
    ISO_TOOL="mkisofs"
fi

echo "[ISO] Using $ISO_TOOL for ISO creation"

# Create ISO directory structure
echo "[ISO] Creating ISO directory structure..."
rm -rf "$ISO_DIR"
mkdir -p "$ISO_DIR/boot/grub"

# Copy kernel and bootloader
echo "[ISO] Copying kernel..."
cp "$BUILD_DIR/kernel.elf" "$ISO_DIR/boot/kernel.elf"
cp "$BUILD_DIR/boot.bin" "$ISO_DIR/boot/boot.bin"

# Create GRUB configuration
echo "[ISO] Creating GRUB configuration..."
cat > "$ISO_DIR/boot/grub/grub.cfg" << 'EOF'
set timeout=5
set default=0

menuentry "NovaT_OS" {
    multiboot /boot/kernel.elf
    boot
}

menuentry "NovaT_OS (Safe Mode)" {
    multiboot /boot/kernel.elf
    boot
}
EOF

# Create README for ISO
cat > "$ISO_DIR/README.txt" << 'EOF'
NovaT_OS - Custom Operating System
===================================

This is a bootable ISO image of NovaT_OS.

To boot:
1. Burn this ISO to a CD/DVD or USB drive
2. Boot from the media
3. Select "NovaT_OS" from the GRUB menu

For USB: Use dd (Linux/Mac) or Rufus (Windows)
  Linux: sudo dd if=NovaT_OS.iso of=/dev/sdX bs=4M status=progress
  (Replace /dev/sdX with your USB device)

For virtual machines:
  - QEMU: qemu-system-x86_64 -cdrom NovaT_OS.iso -m 128M
  - VirtualBox: Attach ISO to optical drive
  - VMware: Use ISO as CD/DVD

Project Repository: https://github.com/Almeris15/NovaT_OS

EOF

# Create ISO image
echo "[ISO] Building ISO image..."
$ISO_TOOL -R -b boot/grub/stage2_eltorito \
    -no-emul-boot \
    -boot-load-size 4 \
    -boot-info-table \
    -o "$ISO_OUTPUT" \
    -V "NovaT_OS" \
    -A "NovaT_OS" \
    -publisher "NovaT_OS Project" \
    "$ISO_DIR" 2>/dev/null || {
    # Fallback: Create ISO without GRUB (for testing)
    echo "[ISO] GRUB boot loader not found, creating data-only ISO..."
    $ISO_TOOL -R \
        -o "$ISO_OUTPUT" \
        -V "NovaT_OS" \
        -A "NovaT_OS" \
        -publisher "NovaT_OS Project" \
        "$ISO_DIR"
}

# Get ISO size
ISO_SIZE=$(du -h "$ISO_OUTPUT" | cut -f1)

echo "[ISO] ======================================"
echo "[ISO] ✓ ISO created successfully!"
echo "[ISO] ======================================"
echo "[ISO] Location: $ISO_OUTPUT"
echo "[ISO] Size: $ISO_SIZE"
echo ""
echo "[ISO] Usage:"
echo "[ISO]   QEMU:       qemu-system-x86_64 -cdrom $ISO_OUTPUT -m 128M"
echo "[ISO]   VirtualBox: Use as optical drive"
echo "[ISO]   USB:        sudo dd if=$ISO_OUTPUT of=/dev/sdX bs=4M"
echo ""
echo "[ISO] Note: This OS uses a custom bootloader."
echo "[ISO]       For CD-ROM boot, a more complete boot system may be needed."

# Clean up
echo "[ISO] Cleaning up temporary files..."
# Keep iso directory for inspection if needed
# rm -rf "$ISO_DIR"

echo "[ISO] Done!"
