# BIOS and UEFI Kernel Boot Contract (Version 3)

The BIOS and UEFI loaders provide the same normalized `boot_params_t` ABI.
They remain separate firmware paths with separate images and validation. This
contract documents the QEMU-tested profiles; it does not claim physical
hardware compatibility.

## Kernel entry

- Both loaders place the flat kernel image at physical `0x100000`. It begins
  with the 32-bit signature `0x41564F4E` and image-format version `1`;
  `_start` follows those eight bytes.
- The kernel runs in x86-64 long mode with paging enabled and interrupts
  disabled. `RDI` points to the version-3 boot parameters. The entry assembly
  establishes its stack, installs the kernel GDT before selecting its data
  segments, clears BSS, and passes the pointer to `kmain_init`.
- Both loaders map physical memory from 0 to 4 GiB using 2 MiB pages in both
  the identity window and the `0xFFFF800000000000` direct-map window.
- Kernel load address, image length, sector count, linked entry address,
  kernel/BSS end, map pointer/count/entry size, and boot source are provided.
  BIOS preserves the boot drive number; UEFI sets it to `UINT32_MAX`.

## Boot parameters and normalized memory map

The packed 152-byte `boot_params_t` is defined in
[`../../kernel/boot/boot_contract.h`](../../kernel/boot/boot_contract.h). Its
version is 3. Memory-map entries are 24 bytes: 64-bit base, 64-bit length,
32-bit type, and 32-bit attributes. Type 1 means usable RAM; type 2 means
reserved. Enabled entries use attribute bit 0.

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
The existing 32-bit word at offset 68 carries the ACPI RSDP physical address
when the UEFI configuration table provides one; BIOS leaves it zero. This lets
the kernel initialize ACPI-discovered TPM interfaces after leaving boot services.

The kernel validates pointer bounds, map dimensions, entry arithmetic, kernel
coverage, and source-specific constraints before initializing its allocator.
The allocator manages page-aligned usable RAM in `[1 MiB, 4 GiB)` and marks
all enabled non-usable map regions reserved. It requires at least 24 MiB of
usable RAM; smaller profiles are rejected with
`[boot] Insufficient usable memory` instead of booting with a starved heap.
The tested profiles are 32, 64, and 128 MiB; 16 MiB is unsupported.

## Framebuffer record

`boot_params_t.fb` is a `boot_fb_info_t`:

| Field | Meaning |
| ----- | ------- |
| `base` | Physical framebuffer address |
| `width`, `height` | Resolution in pixels |
| `pitch` | Bytes per scanline |
| `bpp` | Pixel depth: 15, 16, 24, or 32 |
| `available` | 1 when the record is valid |

The UEFI loader fills the record from the current GOP mode through
`QueryMode`, accepts only linear RGB/BGR or bit-mask modes with 15/16/24/32-bit
depth, and clears `available` when GOP is missing, the mode is BLT-only, or the
framebuffer range does not cover `pitch * height`. It prints
`NovaT UEFI loader: framebuffer <w>x<h> <bpp>bpp` on success and a reason on
failure.

The BIOS loader queries VBE (`INT 10h AX=4F00h/4F01h/4F02h`), prefers a linear
mode that is at least 1024x480 at 32 bpp, then 800+, then 640+ at 32 bpp, then
640+ at 24 bpp, and fills the same record. It prints `[BOOT] VBE mode set` on
success and a reason (`controller query failed`, `signature mismatch`,
`no linear mode`, `set mode failed`) otherwise, leaving the record zeroed.

The kernel rejects an `available` record with a zero address or size, a depth
other than 15/16/24/32, a pitch smaller than `width * bpp / 8`, dimensions
above 16384, or a range that does not fit below 4 GiB. An unavailable record
must be zeroed.

The kernel maps the range into the identity window with `PTE_NOCACHE` (4 KiB
entries replace the bootloader's write-back huge pages), initializes the
framebuffer console, and verifies the mapping with a write/read self-test before
switching away from the VGA text console. Success logs `[fb] console ready
<w>x<h> <bpp>bpp pitch=<n>`; a missing or failed record logs a reason and keeps
the text console.

The record does not carry a pixel order: the console packs pixels as little-endian
BGR (and as 5-6-5 / 5-5-5 for 16/15 bpp), which matches the VBE and OVMF GOP modes
used by the release tests. Firmware that reports RGB-ordered pixels would render
swapped colors; adding a pixel-order field is deferred until a machine needs it.

## Kernel signature record

`boot_params_t.signature` is a `boot_signature_info_t` reserved for T0:

| Field | Meaning |
| ----- | ------- |
| `present` | 1 when the signature record is valid |
| `algorithm` | `BOOT_SIG_ALG_PKCS7_SHA256` (1), 0 when absent |
| `image_base`, `image_size` | Signed image start and byte count |
| `signature`, `signature_size` | Physical signature blob and size |

Both loaders currently leave `present = 0` and zero the record. The kernel
requires an absent record to be fully zeroed and a present record to describe
the loaded kernel image with a signature blob below 4 GiB and at most 1 MiB.
Signing, verification, and rejection of unsigned images arrive with T0.

## TCG2 event-log record

`tcg2_event_log`, `tcg2_event_log_size`, and `tcg2_event_log_format` carry the
firmware TCG2 event log on the UEFI path. Format 0
(`BOOT_EVENTLOG_FORMAT_NONE`) means no log and requires a zero pointer and size;
format 1 is `BOOT_EVENTLOG_FORMAT_TCG2_SHA256`. The UEFI loader measures the
authenticated kernel image into PCR 4, copies the firmware TCG2 log into
loader-owned memory below 4 GiB, and fills these fields. The kernel validates
the Spec ID and Event2 records, extends the same image digest into PCR 8, and
appends its event to the handed-off log. It publishes a bounded text rendering
at `/sys/kernel/measured-boot/log` and over serial. The BIOS path has no EFI
TCG2 protocol and leaves the record absent; absent TPM/log support is non-fatal.
The kernel rejects an unknown format, a format/pointer mismatch, a log that
crosses 4 GiB, or a present format with a zero pointer or size.

## Image checks and validation

- Both builds verify the kernel entry and linker/image boundaries. The BIOS
  loader also checks its staging window and configured disk capacity.
- BIOS validates EDD disk geometry, each sector read, and the kernel
  signature/version before transfer.
- BIOS rejects malformed E820 entries before trusting them: zero-length
  enabled entries, zero types, and `base + length` overflow all fail with
  `[BOOT] E820 map unavailable or malformed`.
- UEFI checks the kernel file size and signature/version before leaving boot
  services, rejects a malformed descriptor map, and rejects a map with no
  usable memory or no coverage for the kernel range. Loader failures are
  printed through the firmware console.
- `make bootloader-test` exercises the BIOS fault cases: short read,
  insufficient capacity, corrupted signature, malformed E820, no usable
  memory, an oversized kernel image claim, a reserved region overlapping the
  kernel, and a 16 MiB low-memory profile.
- `make uefi-map-test` boots three fault-injected UEFI loader variants: two must
  be rejected (`firmware memory map is malformed`, `kernel range is not covered
  by the memory map`) and one mutates the firmware map between `GetMemoryMap`
  and `ExitBootServices` and must recover through the retry path to
  `[shell] ready`.
- `make smoke-test` validates the BIOS path. `make uefi-smoke-test` validates
  the FAT removable-media image with QEMU TCG and OVMF, requiring the same
  kernel memory-map-validation, framebuffer-console, and shell-ready markers.
  Setting `UEFI_TEST_STALE_KEY=1` in a separate build directory forces a stale
  first map key and verifies the retry path.

The BIOS fault cases are injected by patching a case id into the boot-sector
padding at file offset `0x1F4`; the loader reads the marker at `0x7DF4` and
mutates its own collected map or size claims before validating them.
Production images carry a zero case id.

These checks do not provide cryptographic integrity. UEFI Secure Boot and
physical-machine boot are not verified. Smoke tests validate shell startup, the
framebuffer handoff, and the boot-contract log lines, not general subsystem
correctness; they do not exercise the event log or signature verification,
which do not exist yet.
