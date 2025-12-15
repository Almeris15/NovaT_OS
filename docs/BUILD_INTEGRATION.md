# Build System Integration Instructions

## Required Changes to scripts/build.ps1

Since the replace_string_in_file tool is disabled, here are the manual changes needed:

### 1. Add Source File Variables (Line ~55)

After existing file variables, add:
```powershell
    $blockC = Join-Path $kerDir 'block.c'
    $vfsC = Join-Path $kerDir 'fs\vfs.c'
    $btrfsC = Join-Path $kerDir 'fs\btrfs.c'
    $ataC = Join-Path $kerDir 'drivers\ata.c'
```

### 2. Add Object File Variables (Line ~85)

After existing object variables, add:
```powershell
    $blockObj = Join-Path $buildDir 'block.o'
    $vfsObj = Join-Path $buildDir 'vfs.o'
    $btrfsObj = Join-Path $buildDir 'btrfs.o'
    $ataObj = Join-Path $buildDir 'ata.o'
```

### 3. Add Compilation Steps (After line ~145)

Add these before the linker step:
```powershell
    Write-Host '[build] Compiling block.c (x86_64-elf-gcc)'
    x86_64-elf-gcc -m64 -ffreestanding -fno-pic -fno-builtin -nostdlib -mno-red-zone -mcmodel=kernel -c $blockC -o $blockObj

    Write-Host '[build] Compiling ATA driver (x86_64-elf-gcc)'
    x86_64-elf-gcc -m64 -ffreestanding -fno-pic -fno-builtin -nostdlib -mno-red-zone -mcmodel=kernel -c $ataC -o $ataObj

    Write-Host '[build] Compiling VFS (x86_64-elf-gcc)'
    x86_64-elf-gcc -m64 -ffreestanding -fno-pic -fno-builtin -nostdlib -mno-red-zone -mcmodel=kernel -c $vfsC -o $vfsObj

    Write-Host '[build] Compiling Btrfs (x86_64-elf-gcc)'
    x86_64-elf-gcc -m64 -ffreestanding -fno-pic -fno-builtin -nostdlib -mno-red-zone -mcmodel=kernel -c $btrfsC -o $btrfsObj
```

### 4. Update Linker Command (Line ~150+)

Replace the existing linker command with:
```powershell
    Write-Host '[build] Linking kernel.elf (x86_64-elf-ld)'
    x86_64-elf-ld -n -T $ldScript -o $kerElf $kerEntryObj $kerObj $consoleObj $pagingObj $timerObj $heapObj $keyboardObj $taskObj $ipcObj $syncObj $serialObj $panicObj $syscallCObj $syscallAsmObj $vmmObj $usermodeObj $stringObj $blockObj $ataObj $vfsObj $btrfsObj $gdtCObj $gdtAsmObj $idtCObj $idtAsmObj
```

---

## Required Changes to kernel/kernel.c

### 1. Add Includes (Line ~12)

After existing includes, add:
```c
#include "block.h"
#include "fs/vfs.h"
#include "fs/btrfs.h"
#include "drivers/ata.h"
```

### 2. Initialize Storage Subsystems (After ~line 70)

Add after `keyboard_init();`:
```c
    /* Initialize storage and filesystem */
    block_init();
    ata_init();
    vfs_init();
    btrfs_init();
```

### 3. Add Filesystem Mount (After `syscall_init();`)

Add:
```c
    /* Mount btrfs filesystem */
    console_set_color(VGA_YELLOW, VGA_BLACK);
    console_write("\nMounting Filesystem...\n");
    
    /* Register ATA as block device */
    block_ops_t ata_ops = {
        .read = ata_read_sectors,
        .write = ata_write_sectors,
        .get_size = ata_get_sector_count,
        .sync = NULL
    };
    block_register("ata0", &ata_ops, 512);
    
    /* Register btrfs filesystem */
    vfs_ops_t btrfs_ops = {
        .mount = btrfs_mount,
        .open = btrfs_open,
        .read = btrfs_read,
        .stat = btrfs_stat,
        .readdir = btrfs_readdir
    };
    vfs_register("btrfs", &btrfs_ops);
    
    /* Try to mount btrfs from ATA */
    if (vfs_mount("/", "btrfs", "ata0") == 0) {
        console_set_color(VGA_LIGHTGREEN, VGA_BLACK);
        console_write("✓ Filesystem Mounted\n");
    } else {
        console_set_color(VGA_LIGHTRED, VGA_BLACK);
        console_write("✗ Filesystem Mount Failed\n");
    }
```

---

## Files Created

### Storage Driver
- `kernel/drivers/ata.c` - ATA PIO driver implementation
- `kernel/drivers/ata.h` - ATA PIO driver interface

### Block Device Layer
- `kernel/block.c` - Block device manager implementation
- `kernel/block.h` - Block device manager interface

### Virtual Filesystem
- `kernel/fs/vfs.c` - VFS layer implementation
- `kernel/fs/vfs.h` - VFS layer interface

### Btrfs Filesystem
- `kernel/fs/btrfs.c` - Btrfs driver implementation
- `kernel/fs/btrfs.h` - Btrfs driver interface

### Documentation
- `BTRFS_IMPLEMENTATION.md` - Comprehensive Btrfs architecture guide

---

## Expected Build Output (Once Integrated)

```
[build] Assembling bootloader (boot.asm -> boot.bin)
[build] Creating 1.44MB floppy image (os.img)
[build] Writing boot sector into os.img
[build] Starting 64-bit kernel build...

[build] Assembling kernel entry (NASM elf64)
[build] Assembling GDT assembly (NASM elf64)
[build] Assembling IDT assembly (NASM elf64)
[build] Assembling syscall assembly (NASM elf64)

[build] Compiling kernel.c
[build] Compiling console.c
...
[build] Compiling block.c
[build] Compiling ATA driver
[build] Compiling VFS
[build] Compiling Btrfs

[build] Linking kernel.elf (x86_64-elf-ld)
[build] Creating kernel.bin from kernel.elf
[build] Writing kernel into os.img
[build] Done!
```

---

## Expected Runtime Output

When kernel boots with filesystem support:

```
=== NovaT 64-bit Kernel ===
✓ Boot Complete
✓ Long Mode ENABLED
...
✓ Paging Allocator Ready
✓ Heap Allocator Ready

Initializing Timer (PIT)...
✓ Timer @ 100 Hz

Initializing Keyboard...
✓ Keyboard IRQ1 Ready

[block] Initializing block device layer
[ata] Initializing ATA controller
[ata] Disk: 1000000 sectors (488 MB)

Mounting Filesystem...
[vfs] Initializing Virtual Filesystem Layer
[vfs] Registered filesystem: btrfs
[btrfs] Mounting filesystem from ata0
[btrfs] Filesystem mounted successfully
✓ Filesystem Mounted

Memory:
  Free frames: 256832
  
[kernel] Starting scheduler with 4 tasks (3 user-mode)
```

---

## Testing Filesystem

Once integrated and compiled, test with:

```powershell
# Build
.\scripts\build.ps1

# Run with serial output to see filesystem messages
.\scripts\run.ps1
```

Look for:
1. ✓ Filesystem Mounted message
2. Sector read count output: `[ata] Read X sectors`
3. Successful task execution with user mode output

---

## Next Steps

1. **Apply build system changes** (manually or wait for tool re-enable)
2. **Test compilation** with cross-compiler
3. **Boot in QEMU** - observe filesystem initialization
4. **Implement B-tree navigation** for actual file access
5. **Test file reading** via syscalls

---

**Current Status:** Filesystem architecture foundations laid. Ready for integration into build system and B-tree implementation.
