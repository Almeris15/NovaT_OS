# Prerequisites

This project targets x86 and includes a minimal BIOS bootloader, plus a scaffold for a 32-bit hybrid-style kernel. You can build and run the bootloader with NASM + QEMU only; building the kernel requires a cross-compiler.

## Required (bootloader only)

- NASM (assembler): <https://www.nasm.us/>
- QEMU (emulator): <https://www.qemu.org/>

## Optional (kernel build)

- i686-elf GCC cross toolchain (compiler + linker)
  - `i686-elf-gcc` and `i686-elf-ld` must be in PATH
  - Windows install options:
    - MSYS2: Use a community cross package (varies), or build with `binutils` + `gcc` (cross) following OSDev Wiki.
    - Scoop: `scoop bucket add versions` then look for `i686-elf-gcc` packages (community buckets may vary over time).
    - Prebuilt: Search “i686-elf-gcc windows prebuilt” (use trusted sources only).
  - Reference guide: <https://wiki.osdev.org/GCC_Cross-Compiler>

## Verify installation

- NASM: `nasm -v`
- QEMU: `qemu-system-i386 --version`
- Cross GCC: `i686-elf-gcc --version` and `i686-elf-ld -v`

If the cross-compiler is unavailable, the bootloader still builds and runs. The kernel build step is optional and will be skipped by the scripts.
