#!/usr/bin/env bash
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
build_dir="$repo_root/build"
boot_asm="$repo_root/bootloader/boot.asm"
boot_bin="$build_dir/boot.bin"
img_path="$build_dir/os.img"

echo "[build] Starting 64-bit build..."

command -v nasm >/dev/null 2>&1 || { echo "[build] NASM not found; install nasm"; exit 1; }

mkdir -p "$build_dir"

echo "[build] Assembling bootloader (boot.asm -> boot.bin)"
nasm -f bin "$boot_asm" -o "$boot_bin"

echo "[build] Creating 1.44MB floppy image (os.img)"
dd if=/dev/zero of="$img_path" bs=512 count=2880 status=none

echo "[build] Writing boot sector into os.img"
dd if="$boot_bin" of="$img_path" conv=notrunc status=none

echo "[build] Checking for x86_64-elf-gcc/ld toolchain..."
if command -v x86_64-elf-gcc >/dev/null 2>&1 && command -v x86_64-elf-ld >/dev/null 2>&1; then
  CFLAGS=("-m64" "-ffreestanding" "-fno-pic" "-fno-builtin" "-nostdlib" "-mno-red-zone" "-mcmodel=kernel" "-I" "$repo_root/kernel")

  ASM_SOURCES=(kernel_entry.asm gdt.asm idt.asm syscall.asm)
  for src in "${ASM_SOURCES[@]}"; do
    out="$build_dir/$(basename "${src%.*}")_asm.o"
    echo "[build] Assembling $src"
    nasm -f elf64 "$repo_root/kernel/$src" -o "$out"
  done

  C_SOURCES=(
    kernel.c console.c paging.c timer.c heap.c keyboard.c task.c ipc.c sync.c serial.c panic.c syscall.c
    vmm.c usermode.c string.c gdt.c idt.c block.c elf.c libc.c drivers/ata.c fs/vfs.c fs/btrfs.c fs/btrfs_tree.c shell.c
  )
  for src in "${C_SOURCES[@]}"; do
    out="$build_dir/$(basename "${src%.*}").o"
    echo "[build] Compiling $src"
    x86_64-elf-gcc "${CFLAGS[@]}" -c "$repo_root/kernel/$src" -o "$out"
  done

  echo "[build] Linking kernel.elf"
  x86_64-elf-ld -n -T "$repo_root/kernel/linker.ld" -o "$build_dir/kernel.elf" \
    "$build_dir/kernel_entry_asm.o" "$build_dir/kernel.o" "$build_dir/console.o" "$build_dir/paging.o" \
    "$build_dir/timer.o" "$build_dir/heap.o" "$build_dir/keyboard.o" "$build_dir/task.o" "$build_dir/ipc.o" "$build_dir/sync.o" \
    "$build_dir/serial.o" "$build_dir/panic.o" "$build_dir/syscall.o" "$build_dir/syscall_asm.o" "$build_dir/vmm.o" \
    "$build_dir/usermode.o" "$build_dir/string.o" "$build_dir/gdt.o" "$build_dir/gdt_asm.o" "$build_dir/idt.o" \
    "$build_dir/idt_asm.o" "$build_dir/block.o" "$build_dir/elf.o" "$build_dir/libc.o" "$build_dir/ata.o" "$build_dir/vfs.o" \
    "$build_dir/btrfs.o" "$build_dir/btrfs_tree.o" "$build_dir/shell.o"

  echo "[build] Converting kernel.elf to flat binary"
  x86_64-elf-objcopy -O binary "$build_dir/kernel.elf" "$build_dir/kernel.bin"

  echo "[build] Writing kernel to disk image (sector 2+)"
  dd if="$build_dir/kernel.bin" of="$img_path" bs=512 seek=1 conv=notrunc status=none

  echo "[build] Kernel built: $build_dir/kernel.elf"
else
  echo "[build] Skipping kernel build (x86_64-elf-gcc/ld not found). Install a cross toolchain or use distro packages (e.g., x86_64-elf-gcc)."
fi

echo "[build] Done. Image created at: $img_path"
echo "[build] Next: run scripts/run.sh to boot in QEMU."
