# Boot and Deployment Status

## Supported development boot

The verified development profile is the raw image built by the root `Makefile`, launched as an IDE disk in QEMU through the custom BIOS loader:

```bash
make clean && make
make run
```

This profile has reached the interactive kernel shell. It is a QEMU smoke test, not a general deployment guarantee. See [Quick Start](QUICK_START.md) for the selected QEMU binary and logs.

## Not currently supported or verified

- UEFI boot: no UEFI loader is implemented.
- Physical hardware: no reference machine has been validated.
- USB or CD-ROM boot: the current image layout and loader have not been validated for these devices.
- VirtualBox, VMware, or other VM products: no compatible configuration has been established.
- ISO boot: `make iso` invokes a GRUB/Multiboot recipe, but this kernel has not been shown to be a Multiboot kernel. If the GRUB boot image is missing, the script can produce a data-only ISO. Neither result is a supported boot image.
- `make bootable`: this copies `build/os.img` to `build/NovaT_OS-bootable.img`; it does not convert it to a new USB-compatible format or prove it boots from USB.

Do not use these artifacts to overwrite disks or attempt physical installation. In particular, do not follow the `dd` instructions printed by legacy helper scripts.

## Image contents

The root build creates a 1.44 MiB raw image with a project-specific BIOS layout. The first sector contains the boot code, additional loader code is placed in the image, and the kernel binary is written starting at LBA 10. This is not a partitioned general-purpose disk image and is not a UEFI system partition.

`build/kernel.elf` is the linked kernel, and `build/boot.bin` is the assembled bootloader. The raw disk image used by the QEMU profile is `build/os.img`.

## Safe future hardware testing

Bare-metal testing is a roadmap goal, not a current deployment instruction. Before attempting it, the project must document a specific reference machine, a removable-media boot format, diagnostics, and a recovery procedure. Initial tests should boot read-only from removable media and must not repartition or write to internal disks. See [Roadmap](ROADMAP.md).
