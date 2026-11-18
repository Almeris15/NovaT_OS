# Boot and Deployment Status

## Verified QEMU development boots

The root `Makefile` builds the custom BIOS image, which boots as an IDE disk:

```bash
make clean && make
make run
make smoke-test
```

The separate UEFI image is a FAT16 removable-media disk with
`EFI/BOOT/BOOTX64.EFI` and `kernel.bin`:

```bash
make uefi-image
make uefi-smoke-test
```

Both profiles reach the interactive kernel shell in QEMU. The UEFI test uses
OVMF and emulated USB storage. These are VM smoke tests, not general deployment
guarantees. See [Quick Start](QUICK_START.md) for QEMU profiles and logs.

## Not currently supported or verified

- Physical UEFI/USB boot: only the OVMF/QEMU profile has been validated; no physical firmware or USB controller has been tested.
- Physical hardware: no reference machine has been validated.
- USB or CD-ROM boot: the current image layout and loader have not been validated for these devices.
- VirtualBox, VMware, or other VM products: no compatible configuration has been established.
- ISO boot: `make iso` invokes a GRUB/Multiboot recipe, but this kernel has not been shown to be a Multiboot kernel. If the GRUB boot image is missing, the script can produce a data-only ISO. Neither result is a supported boot image.
- `make bootable`: this copies `build/os.img` to `build/NovaT_OS-bootable.img`; it does not convert it to a new USB-compatible format or prove it boots from USB.

Do not use these artifacts to overwrite disks or attempt physical installation. In particular, do not follow the `dd` instructions printed by legacy helper scripts.

## Image contents

The BIOS image is a project-specific raw layout: the first sector contains the
boot code, additional loader code is placed in the image, and the kernel binary
starts at LBA 10. It is not a partitioned general-purpose disk image or a UEFI
system partition. The separate UEFI image is a FAT16 volume created for the
tested QEMU profile; neither image is validated for physical installation.

`build/kernel.elf` is the linked kernel, and `build/boot.bin` is the assembled bootloader. The raw disk image used by the QEMU profile is `build/os.img`.

## Safe future hardware testing

Bare-metal testing is a roadmap goal, not a current deployment instruction. Before attempting it, the project must document a specific reference machine, a removable-media boot format, diagnostics, and a recovery procedure. Initial tests should boot read-only from removable media and must not repartition or write to internal disks. See [Roadmap](../ROADMAP.md).
