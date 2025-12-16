#!/usr/bin/env bash
set -euo pipefail

# NovaT_OS Bootable USB/ISO Creation Script
# Creates a hybrid bootable image

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
BUILD_DIR="$PROJECT_ROOT/build"
USB_OUTPUT="$BUILD_DIR/NovaT_OS-bootable.img"

echo "[USB] NovaT_OS Bootable Image Creation"
echo "[USB] ==================================="

# Check if build exists
if [[ ! -f "$BUILD_DIR/os.img" ]]; then
    echo "[USB] Error: OS image not found. Run 'make all' first."
    exit 1
fi

# Create bootable image (1.44MB floppy format, already bootable)
echo "[USB] Creating bootable USB/CD image..."
cp "$BUILD_DIR/os.img" "$USB_OUTPUT"

# Get image size
IMG_SIZE=$(du -h "$USB_OUTPUT" | cut -f1)

echo "[USB] =========================================="
echo "[USB] ✓ Bootable image created successfully!"
echo "[USB] =========================================="
echo "[USB] Location: $USB_OUTPUT"
echo "[USB] Size: $IMG_SIZE"
echo ""
echo "[USB] Deployment options:"
echo ""
echo "[USB] 1. USB Drive (Linux/Mac):"
echo "[USB]    sudo dd if=$USB_OUTPUT of=/dev/sdX bs=4M status=progress"
echo "[USB]    (Replace /dev/sdX with your USB device - e.g., /dev/sdb)"
echo "[USB]    Find device: lsblk or sudo fdisk -l"
echo ""
echo "[USB] 2. USB Drive (Windows):"
echo "[USB]    Use Rufus or Win32DiskImager"
echo "[USB]    Select $USB_OUTPUT"
echo "[USB]    Use DD mode"
echo ""
echo "[USB] 3. CD-ROM (using ISO from make-iso.sh):"
echo "[USB]    Burn build/NovaT_OS.iso to CD/DVD"
echo ""
echo "[USB] 4. VirtualBox:"
echo "[USB]    - Create new VM (Type: Other, 64-bit)"
echo "[USB]    - Add $USB_OUTPUT as floppy or raw disk"
echo "[USB]    - Or use build/NovaT_OS.iso as CD-ROM"
echo ""
echo "[USB] 5. VMware:"
echo "[USB]    - Use $USB_OUTPUT as raw disk image"
echo "[USB]    - Or mount build/NovaT_OS.iso"
echo ""
echo "[USB] WARNING: DD will DESTROY all data on target device!"
echo "[USB]          Double-check device name before running!"

echo ""
echo "[USB] Done!"
