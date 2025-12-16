# NovaT_OS Deployment Guide

This guide explains how to deploy NovaT_OS to physical hardware or virtual machines.

## Build Deployment Images

```bash
# Build everything
make all

# Create ISO for CD-ROM
make iso

# Create bootable disk image for USB
make bootable
```

## Deployment Options

### Option 1: USB Drive (Recommended for physical hardware)

**Linux/Mac:**
```bash
# Find your USB device
lsblk
# or
sudo fdisk -l

# Write image to USB (DESTROYS ALL DATA ON USB!)
sudo dd if=build/NovaT_OS-bootable.img of=/dev/sdX bs=4M status=progress
sudo sync

# Replace /dev/sdX with your actual USB device (e.g., /dev/sdb)
# WARNING: Double-check the device name! Wrong device will destroy data!
```

**Windows:**
1. Download [Rufus](https://rufus.ie/) or Win32DiskImager
2. Select `build/NovaT_OS-bootable.img`
3. Select your USB drive
4. Choose "DD Image" mode
5. Click Start

### Option 2: CD-ROM

1. Use `build/NovaT_OS.iso`
2. Burn to CD/DVD using:
   - Linux: `brasero`, `k3b`, or `growisofs`
   - Mac: Disk Utility
   - Windows: ImgBurn, CDBurnerXP

### Option 3: QEMU (Virtual Machine)

```bash
# Run with curses display (terminal)
make run

# Run ISO image
make test-iso

# Run with serial output
make run-serial

# Debug mode
make debug
```

### Option 4: VirtualBox

1. Create new VM:
   - Type: Other
   - Version: Other/Unknown 64-bit
   - RAM: 128MB minimum
   - No hard disk needed

2. **For USB/Disk image:**
   - Settings → Storage → Add Floppy Controller
   - Add `NovaT_OS-bootable.img`
   
   OR
   
   - Settings → Storage → SATA Controller
   - Add → Hard Disk → Choose existing
   - Select `NovaT_OS-bootable.img`
   - Mark as bootable in boot order

3. **For ISO:**
   - Settings → Storage → IDE Controller → Add CD/DVD
   - Select `NovaT_OS.iso`

4. Start the VM

### Option 5: VMware

1. Create new VM:
   - Guest OS: Other → Other 64-bit
   - RAM: 128MB minimum

2. **For disk image:**
   - Add → Hard Disk → Use existing virtual disk
   - Select `NovaT_OS-bootable.img`

3. **For ISO:**
   - CD/DVD → Use ISO image
   - Select `NovaT_OS.iso`

4. Power on the VM

## Boot Process

1. System BIOS/UEFI loads the bootloader from first sector
2. Bootloader switches to 64-bit mode
3. Bootloader loads kernel from disk
4. Kernel initializes and displays welcome screen

## System Requirements

**Minimum:**
- x86-64 (AMD64/Intel 64) processor
- 1MB RAM
- 1.44MB storage (floppy/USB/CD)

**Recommended:**
- 128MB RAM for better performance
- VGA-compatible display
- PS/2 or USB keyboard

## Troubleshooting

**System doesn't boot:**
- Ensure BIOS/UEFI is set to boot from USB/CD
- Disable Secure Boot in UEFI settings
- Try Legacy/CSM mode instead of UEFI

**Black screen:**
- Wait a few seconds (kernel is initializing)
- Try pressing Enter or a key
- Check VGA compatibility

**Kernel panic:**
- Note the error message
- Check hardware compatibility
- Verify image was written correctly

**USB not recognized:**
- Some systems need USB Legacy support enabled
- Try different USB ports
- Ensure USB is formatted correctly (DD mode)

## Files Generated

- `build/os.img` - Raw bootable image (1.44MB floppy format)
- `build/NovaT_OS-bootable.img` - Copy of os.img for deployment
- `build/NovaT_OS.iso` - ISO 9660 format for CD-ROM
- `build/kernel.elf` - ELF format kernel binary
- `build/boot.bin` - Bootloader binary

## Safety Notes

⚠️ **WARNING:** Using `dd` command can destroy data if wrong device is selected!

Always:
1. Double-check device name with `lsblk` or `fdisk -l`
2. Ensure USB drive is unmounted before writing
3. Verify the device path (should be like `/dev/sdb`, NOT `/dev/sdb1`)
4. Back up any data on the USB drive first

## Development Testing

For development, use QEMU instead of physical hardware:

```bash
make run          # Quick test with curses display
make run-serial   # Test with serial console
make debug        # Debug with GDB
```

## License

See main project README for license information.
