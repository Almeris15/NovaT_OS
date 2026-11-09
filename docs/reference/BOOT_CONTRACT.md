# BIOS and UEFI Kernel Boot Contract (Version 2)

The BIOS and UEFI loaders provide the same normalized `boot_params_t` ABI.
They remain separate firmware paths with separate images and validation. This
contract documents the QEMU-tested profiles; it does not claim physical
hardware compatibility.

## Kernel entry

- Both loaders place the flat kernel image at physical `0x100000`. It begins
  with the 32-bit signature `0x41564F4E` and image-format version `1`;
  `_start` follows those eight bytes.
- The kernel runs in x86-64 long mode with paging enabled and interrupts
  disabled. `RDI` points to the version-2 boot parameters. The entry assembly
  establishes its stack, installs the kernel GDT before selecting its data
  segments, clears BSS, and passes the pointer to `kmain_init`.
- Both loaders map physical memory from 0 to 4 GiB using 2 MiB pages in both
  the identity window and the `0xFFFF800000000000` direct-map window.
- Kernel load address, image length, sector count, linked entry address,
  kernel/BSS end, map pointer/count/entry size, and boot source are provided.
  BIOS preserves the boot drive number; UEFI sets it to `UINT32_MAX`.

## Boot parameters and normalized memory map

The packed 72-byte `boot_params_t` is defined in
[`../kernel/boot_contract.h`](../kernel/boot_contract.h). Its version is 2.
Memory-map entries are 24 bytes: 64-bit base, 64-bit length, 32-bit type, and
32-bit attributes. Type 1 means usable RAM; type 2 means reserved. Enabled
entries use attribute bit 0.

The BIOS loader stores up to 64 E820 entries at physical `0x5000`, with boot
parameters at `0x4F00`. The kernel requires those exact addresses for the BIOS
source and rejects enabled reserved ranges overlapping the kernel.

The UEFI loader reads `\kernel.bin` from the FAT16 removable-media image
containing `EFI/BOOT/BOOTX64.EFI`. It reserves the kernel at `0x100000`, then
allocates the parameters, normalized map, page tables, transition code, and
kernel stack through UEFI memory services below 4 GiB. Those allocations stay
reserved. The normalized map has capacity for 256 entries; conventional
memory and boot-services code/data become usable after `ExitBootServices`,
while loader, runtime, and other firmware ranges remain reserved. The loader
re-reads the memory map and retries `ExitBootServices` with the current key.

The kernel validates pointer bounds, map dimensions, entry arithmetic, kernel
coverage, and source-specific constraints before initializing its allocator.
The allocator manages page-aligned usable RAM in `[1 MiB, 4 GiB)` and marks
all enabled non-usable map regions reserved.

## Image checks and validation

- Both builds verify the kernel entry and linker/image boundaries. The BIOS
  loader also checks its staging window and configured disk capacity.
- BIOS validates EDD disk geometry, each sector read, and the kernel
  signature/version before transfer.
- UEFI checks the kernel file size and signature/version before leaving boot
  services. Loader failures are printed through the firmware console.
- `make bootloader-test` exercises BIOS short-read, insufficient-capacity,
  and corrupted-signature rejection.
- `make smoke-test` validates the BIOS path. `make uefi-smoke-test` validates
  the FAT removable-media image with QEMU TCG and OVMF, requiring the same
  kernel memory-map-validation and shell-ready markers. Setting
  `UEFI_TEST_STALE_KEY=1` in a separate build directory forces a stale first
  map key and verifies the retry path.

These checks do not provide cryptographic integrity. UEFI Secure Boot,
malformed firmware-map injection, descriptor-map mutation between reads, and
physical-machine boot are not verified.
Timer IRQ0 remains masked, and smoke tests validate shell startup rather than
general subsystem correctness.
