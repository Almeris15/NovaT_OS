# NovaT OS – Minimal Bootloader Project

A minimal x86 OS project starting with a 16-bit MBR bootloader written in NASM. The bootloader clears the screen, prints a message, and halts. Build scripts generate a bootable floppy image you can run in QEMU.

## Prerequisites

- NASM assembler: https://www.nasm.us/
- QEMU (for running): https://www.qemu.org/
- Windows PowerShell (built-in on Windows)

Ensure `nasm` and `qemu-system-i386` are available in your `PATH`.

## Project Structure

- bootloader/boot.asm — 16-bit MBR boot sector (512 bytes with 0xAA55 signature)
- scripts/build.ps1 — Assembles bootloader and creates `build/os.img`
- scripts/run.ps1 — Boots the image in QEMU
- scripts/clean.ps1 — Removes the `build/` directory
- .gitignore — Ignores build artifacts

## Quick Start

1. Open a PowerShell window in this repository root.
2. Build the image:

   ```powershell
   ./scripts/build.ps1
   ```

3. Run in QEMU:

   ```powershell
   ./scripts/run.ps1
   ```

You should see: `NovaT OS bootloader: Hello from MBR!`

## Next Steps

- Add a second-stage loader to read more sectors via BIOS (INT 13h).
- Implement a simple kernel (C or ASM), switch to 32-bit protected mode, and jump to kernel entry.
- Introduce a proper disk layout and/or filesystem to load the kernel.

## Notes

- The current bootloader is a single-stage MBR and does not load a kernel yet. It’s a solid base to iterate on while you implement your own loader stages.
