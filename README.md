# NovaT OS – Minimal Bootloader Project

A minimal x86 OS project starting with a 16-bit MBR bootloader written in NASM. The bootloader clears the screen, prints a message, and halts. Build scripts generate a bootable floppy image you can run in QEMU.

## Prerequisites

See [PREREQS.md](PREREQS.md) for full details. Minimum to run the bootloader:

- NASM assembler: <https://www.nasm.us/>
- QEMU (for running): <https://www.qemu.org/>
- Windows PowerShell (built-in on Windows)

Optional (for kernel scaffold build): `i686-elf-gcc` and `i686-elf-ld` in PATH.

## Project Structure

- bootloader/boot.asm — 16-bit MBR boot sector (512 bytes with 0xAA55 signature)
- scripts/build.ps1 — Assembles bootloader and creates `build/os.img`
- scripts/run.ps1 — Boots the image in QEMU
- scripts/clean.ps1 — Removes the `build/` directory
- .gitignore — Ignores build artifacts
- kernel/kernel.c — Freestanding C kernel scaffold (hybrid architecture)
- kernel/kernel_entry.asm — 32-bit entry that calls `kmain`
- kernel/linker.ld — Simple i386 ELF linker script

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

### Optional: build the kernel scaffold (if cross-compiler is installed)

```powershell
./scripts/build.ps1
```

If `i686-elf-gcc` is available, this generates `build/kernel.elf`. The current bootloader does not yet load the kernel; this is a scaffold for the upcoming hybrid kernel.

## Next Steps

- Add a second-stage loader to read more sectors via BIOS (INT 13h).
- Implement a simple kernel (C or ASM), switch to 32-bit protected mode, and jump to kernel entry.
- Introduce a proper disk layout and/or filesystem to load the kernel.
- Evolve toward a hybrid kernel: minimal core (scheduling, IPC, VM) with in-kernel services/modules.

## Notes

- The current bootloader is a single-stage MBR and does not load a kernel yet. It’s a solid base to iterate on while you implement your own loader stages.
