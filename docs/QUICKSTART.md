# Quick Start Guide - Running the Kernel

## Prerequisites

### Windows 10/11
- [ ] NASM assembler installed and in PATH
  - Download: https://www.nasm.us/
  - Verify: `nasm -version`

- [ ] QEMU installed
  - Download: https://www.qemu.org/
  - Verify: `qemu-system-x86_64 -version`

- [ ] x86_64-elf-gcc and x86_64-elf-ld (MSYS2 or prebuilt)
  - If building: see MSYS2 instructions below
  - Verify once available: `x86_64-elf-gcc --version`

### MSYS2 Build (if needed)

Open MSYS2 UCRT64 and run:
```bash
# Install dependencies
pacman -S wget tar gzip diffutils

# Create build directory
cd /tmp
mkdir -p binutils-gcc && cd binutils-gcc

# Download and build binutils
wget https://ftp.gnu.org/gnu/binutils/binutils-2.41.tar.xz
tar xf binutils-2.41.tar.xz
cd binutils-2.41
./configure --target=x86_64-elf --disable-nls --disable-werror --disable-sframe
make -j$(nproc) && make install
cd ..

# Download and build GCC
wget https://ftp.gnu.org/gnu/gcc/gcc-13.2.0/gcc-13.2.0.tar.xz
tar xf gcc-13.2.0.tar.xz
cd gcc-13.2.0
./configure --target=x86_64-elf --disable-nls --enable-languages=c --without-headers
make -j$(nproc) all-gcc && make install-gcc
```

Then add `/usr/local/bin` to Windows PATH.

## Building the Kernel

### Step 1: Navigate to Project
```powershell
cd c:\Users\pierr\OneDrive\Documents\GitHub\NovaT_OS
```

### Step 2: Build
```powershell
.\scripts\build.ps1
```

**Expected Output:**
```
[build] Starting 64-bit build...
[build] Assembling bootloader...
[build] Creating 1.44MB floppy image...
[build] Writing boot sector...
[build] Compiling kernel.c...
[build] Compiling console.c...
[build] Compiling paging.c...
[build] Compiling timer.c...
[build] Compiling heap.c...
[build] Compiling keyboard.c...
[build] Compiling task.c...
[build] Linking kernel.elf...
[build] Done. Image created at: ... \build\os.img
```

### Step 3: Run in QEMU
```powershell
.\scripts\run.ps1
```

**QEMU Window Opens:**
- Colorful boot messages
- ">>> Ready for keyboard input <<<"
- "Type something (10 chars or Enter):"
- Type characters (they echo to screen)
- Press Enter to finish
- Kernel displays what you typed and halts

## What to Expect

### Boot Messages (on QEMU)
```
=== NovaT 64-bit Kernel ===
✓ Boot Complete
✓ Long Mode ENABLED
✓ GDT + IDT Active
✓ Paging Allocator Ready
✓ Heap Allocator Ready

Initializing Timer (PIT)...
✓ Timer @ 100 Hz

Initializing Keyboard...
✓ Keyboard IRQ1 Ready

Memory:
  Free frames: 65280

>>> Ready for keyboard input <<<
Waiting 3 seconds...

Uptime: 3 seconds

Type something (10 chars or Enter):
_
```

### Interactive Test
1. Each key press echoes immediately
2. Supports alphanumeric and symbols
3. Enter terminates input
4. Displayed result: "You entered: ..."
5. Kernel halts

## File Structure

```
NovaT_OS/
├── bootloader/
│   └── boot.asm                 (512-byte bootloader)
├── kernel/
│   ├── kernel.c                 (Main initialization)
│   ├── kernel_entry.asm         (64-bit entry point)
│   ├── console.c/.h             (VGA text driver + printf)
│   ├── paging.c/.h              (Page frame allocator)
│   ├── timer.c/.h               (PIT interrupt handler)
│   ├── heap.c/.h                (malloc/free allocator) ← NEW
│   ├── keyboard.c/.h            (PS/2 keyboard driver) ← NEW
│   ├── task.c/.h                (Task management) ← NEW
│   ├── gdt.c/.asm/.h            (Global descriptor table)
│   ├── idt.c/.asm/.h            (Interrupt descriptor table)
│   ├── linker.ld                (ELF linker script)
├── scripts/
│   ├── build.ps1                (PowerShell build script)
│   ├── clean.ps1                (Cleanup)
│   └── run.ps1                  (QEMU launcher)
├── build/                        (Generated files)
│   ├── boot.bin
│   ├── kernel.elf
│   ├── kernel.bin
│   ├── os.img                   (Final bootable image)
│   └── *.o                      (Object files)
├── README.md                     (Project overview)
├── REQUIREMENT.md                (Original spec)
├── IMPLEMENTATION.md             (Feature summary)
├── KEYBOARD_HEAP_TASK_API.md     (API reference)
├── STATUS.md                     (Completion status)
└── COMPLETION_CHECKLIST.md       (What's done)
```

## Troubleshooting

### "x86_64-elf-gcc not found"
**Solution:** Build from MSYS2 or add to PATH
```powershell
$env:PATH += ";C:\msys64\usr\local\bin"
.\scripts\build.ps1
```

### QEMU doesn't start
**Solution:** Check QEMU installation
```powershell
Get-Command qemu-system-x86_64
# If not found, install from: https://www.qemu.org/download/
```

### Bootloader assembles but kernel doesn't
**Cause:** x86_64-elf-gcc missing (script skips it)
**Solution:** Install toolchain, then retry build

### Kernel boots but no output
**Cause:** Console not initialized
**Solution:** Check `console_init()` in kmain()

### Keyboard doesn't work in QEMU
**Cause:** PS/2 emulation may vary
**Workaround:** Try different QEMU flags (check run.ps1)

## Development Tips

### Debugging Output
Use `console_printf()` for formatted debugging:
```c
console_printf("PID=%d, State=%s\n", task->pid, state_name);
```

### Adding to Build
Edit `scripts/build.ps1` to compile new .c files:
```powershell
Write-Host '[build] Compiling mymodule.c'
x86_64-elf-gcc -m64 ... -c mymodule.c -o mymodule.o
# Add $mymoduleObj to linker command
```

### Interrupt Debugging
Check IRQ handler registration:
```c
idt_install_irq(1, keyboard_handler);  // IRQ1 = keyboard
idt_install_irq(0, timer_handler);     // IRQ0 = timer
```

### Memory Debugging
Check heap state:
```c
task_t* task = (task_t*)malloc(sizeof(task_t));
if (!task) {
    console_write("Memory allocation failed!\n");
}
```

## Next Steps

1. **Verify Compile Success**
   - [ ] Boot messages appear
   - [ ] Keyboard responsive

2. **Test Task Creation**
   - Add to kmain(): `task_t* t = task_create("Test");`
   - Compile & verify no errors

3. **Implement Scheduler**
   - Add context switch in timer handler
   - Call `task_next_ready()`
   - Execute first task

4. **Add System Calls**
   - Create syscall interface
   - Implement fork(), exec(), exit()
   - Test multitasking

## References

- **x86_64 Assembly:** https://en.wikibooks.org/wiki/X86_Assembly/64-bit_instructions
- **PS/2 Keyboard:** https://wiki.osdev.org/PS/2_Keyboard
- **QEMU Manual:** https://qemu.weilnetz.de/doc/
- **GCC Inline ASM:** https://gcc.gnu.org/onlinedocs/gcc/Using-Inline-Assembly-with-C-Code.html

## Support Files

- API Reference: See `KEYBOARD_HEAP_TASK_API.md`
- Status: See `STATUS.md`
- Features: See `IMPLEMENTATION.md`
- Checklist: See `COMPLETION_CHECKLIST.md`

---

**Last Updated:** After keyboard, heap, task implementation
**Status:** Ready to compile and test
