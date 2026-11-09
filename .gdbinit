# .gdbinit for interactive debugging of NovaT_OS under QEMU

## Usage: run `gdb build/kernel.elf` and it will auto-connect to QEMU's gdb stub

set architecture i386:x86-64
set pagination off
file build/kernel.elf
target remote :1234

## Helpful breakpoints around the scheduler handoff and VGA dump

break scheduler_start
break scheduler_bootstrap
break dump_vga_to_serial

continue
