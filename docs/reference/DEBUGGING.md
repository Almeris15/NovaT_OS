# NovaT_OS Debugging Guide

**Last Updated:** 2026-12-19

---

## Quick Debug Commands

### Build & Run

```bash
# Full debug build
make clean && make DEBUG=1 VMM_DEBUG=1

# Run with serial logging (captures to build/log/serial.log)
make run-serial

# Run with QEMU interrupt logging (for IRQ debugging)
make debug-int

# Run with GDB (QEMU pauses on port 1234)
make debug
```

### Log Files

| Log File | Description |
| ---------- | ------------- |
| `build/log/serial.log` | Serial output from COM1 |
| `build/log/qemu_debug.log` | QEMU debug output |
| `build/log/qemu_int.log` | Interrupt/exception trace (from `make debug-int`) |
| `build/log/gdb_probe.log` | Automated GDB probe output |

---

## IRQ Debugging

### Timer IRQ (FIXED)

**Previous issue:** Double fault (exception 8) when unmasking IRQ0 (timer). **Root cause:** Stack alignment in `irq_common`.

**Fix applied:** Stack alignment corrected — CPU pushes 40 bytes (SS, RSP, RFLAGS, CS, RIP), stub pushes 16 bytes (error_code + vector), `irq_common` pushes 120 bytes (rax..r15). Total: 176 bytes (176 % 16 = 0 ✓). IST1 used for Double Fault handler (vector 8).

**Current behavior:** Timer IRQ fires at 100Hz, calls `timer_handler()` → `scheduler_tick()` → preemptive multitasking.

### Debugging Steps

1. **Enable interrupt logging:**

   ```bash
   make debug-int
   # Output in build/log/qemu_int.log
   ```

2. **Check serial breadcrumbs:**

   ```bash
   # In serial output, look for:
   I    # IRQ breadcrumb (every timer tick)
   H    # Heartbeat (every 100 ticks = 1s)
   ```

3. **GDB attach for deeper analysis:**

   ```bash
   # Terminal 1:
   make debug
   
   # Terminal 2:
   gdb build/kernel.elf
   (gdb) target remote :1234
   (gdb) break timer_handler
   (gdb) break irq_common
   (gdb) continue
   ```

### Key Breakpoints

```gdb
# In .gdbinit (auto-loaded)
break scheduler_start
break scheduler_bootstrap
break timer_handler
break vmm_page_fault_handler
break syscall_handler
```

### QEMU Debug Flags

```bash
# Interrupt + CPU reset logging
-d int,cpu_reset

# Log to file
-D build/log/qemu_int.log

# No reboot on panic
-no-reboot
```

### Analyzing `qemu_int.log`

Look for:

```bash
v=20 e=0000 i=1 cpl=0 IP=0008:...  # Timer IRQ (vector 0x20)
v=08 e=0000 i=0 cpl=0 IP=0008:...  # Double fault (vector 8)
check_exception old: 0xffffffff new 0x8
```

---

## Page Fault Debugging

### VMM Debug Build

```bash
make DEBUG=1 VMM_DEBUG=1
```

### Serial Output Patterns

```bash
[vmm] Demand-paged: 0x7ff... -> 0x... (flags=0x...)
[vmm] Stack grown: new base=0x..., guard=0x...
[vmm] User page fault at 0x... (error code: 0x...) - sending SIGSEGV
```

### Error Code Bits

| Bit | Meaning |
| ----- | --------- |
| 0 (P) | 0 = page not present, 1 = protection violation |
| 1 (W/R) | 0 = read, 1 = write |
| 2 (U/S) | 0 = supervisor, 1 = user |

---

## GDB Debugging

### Common Commands

```gdb
# Inspect current task
(gdb) print current_task
(gdb) print current_task->pid
(gdb) print current_task->state

# Inspect page tables
(gdb) print/x current_task->page_table

# Inspect VMM
(gdb) print vmm_page_fault_handler

# Step through scheduler
(gdb) break scheduler_tick
(gdb) commands
> print current_task->pid
> continue
> end
```

### Memory Inspection

```gdb
# Physical to virtual (kernel base = 0xFFFF800000000000)
(gdb) print/x (void*)(0x100000 + 0xFFFF800000000000)

# Read physical memory via QEMU monitor
(qemu) pmm 0x100000 64
```

---

## Serial Debugging

### COM1 Breadcrumbs (from assembly)

```asm
; Single byte output to COM1 (0x3F8)
mov dx, 0x3F8
mov al, 'X'
out dx, al
```

### Used Breadcrumbs

| Byte | Location | Meaning |
| ------ | ---------- | --------- |
| `I` | `irq_common` | IRQ arrived |
| `H` | `timer_handler` | Heartbeat (1s) |
| `S` | `kernel.c` pre-STI | STI reached |
| `G` | `kernel.c` post-STI | Scheduler starting |
| `9` | `kernel.c` pre-scheduler | Bootstrap |
| `0` | `kernel.c` post-scheduler | Should not return |

---

## GDB Probe Script

```bash
# Automated 20-second GDB probe
bash scripts/shell/gdb-probe.sh
# Output: build/log/gdb_probe.log
```

---

## Module Bisect (for crashes)

```bash
# Bisect which module causes crash
bash scripts/shell/module_bisect.sh
```

---

## Common Issues & Fixes

| Issue | Likely Cause | Fix |
| ------- | -------------- | ----- |
| Triple fault | IDT corruption / bad IST | Verify IDT base/limit, check IST1 for vector 8 |
| Page fault in kernel | NULL pointer deref | Check `vmm_page_fault_handler` |
| User program crashes | Stack overflow / invalid access | Check guard page logic; signals delivered instead of panic |
| QEMU hangs | Interrupt storm / no EOI | Check PIC EOI handling in all IRQ handlers |
| Scheduler not switching | Timer IRQ not unmasked | Verify PIC mask in `scheduler_bootstrap()` |

---

## Watchdog and Reliability Gates

- `make scheduler-test` boots `pc` (PIT) and `q35` (LAPIC) with the scheduler
  self-test/stress profile (`SCHEDULER_STRESS_SECONDS`, default 60). The stall
  watchdog is armed during the soak and a forced diagnostic is required before
  it; search the serial log for `[watchdog] stall detected: forced-selftest`,
  `[watchdog] armed`, and `[schedstress] soak PASSED`. A stall prints the current
  task/phase and a diagnostic dump, then aborts the gate.
- `make concurrency-test` boots `q35` with AHCI, xHCI/HID/USB-MSC, and e1000
  fixtures under the watchdog; marker lines report storage, cache, USB, network
  echo/ping, counter, watchdog, and final `PASS` status. On a timeout inspect
  `build/concurrency-test/log/serial.log` and the QEMU log.
- `make btrfs-fsck BTRFS_FSCK_IMAGE=<image>` runs the read-only host-side
  filesystem/checksum/extent-tree and allocator walk and prints the same
  diagnostics used by the Btrfs transaction/data/crash gates.
- `make memory-test` prints `[memtest]` heap accounting, canary, and
  page-table-exhaustion recovery markers; `make acpi-test` prints the
  `[acpi-fuzz]` parser mutation result.

---

## Useful QEMU Monitor Commands

```bash
# Enter monitor: Ctrl+A then C (in serial mode)
(qemu) info registers
(qemu) info pic
(qemu) info idt
(qemu) info gdt
(qemu) xp /20x 0x100000
(qemu) pmm 0x100000 64
```

---

## Adding New Debug Breadcrumbs

### In C code

```c
__asm__ __volatile__("mov $0x3F8, %%dx; mov $'X', %%al; out %%al, %%dx" ::: "dx", "al");
```

### In Assembly

```asm
mov dx, 0x3F8
mov al, 'X'
out dx, al
```

---

## Debug Build Flags

| Flag | Effect |
| ------ | -------- |
| `DEBUG=1` | `-Og -g` instead of `-O2` |
| `VMM_DEBUG=1` | Enable VMM debug prints |
| `MINIMAL=1` | Minimal kernel (faster build) |

---

## Revision History

| Date | Changes |
| ------ | --------- |
| 2026-09-04 | Updated Timer IRQ section: double fault fixed; stack alignment confirmed; IST1 added for double fault handler |
| 2026-09-02 | Initial debugging guide |
| 2026-11-09 | Typo and Mardown warnings change |
| 2026-12-19 | Documented watchdog/scheduler/concurrency reliability gates, `make btrfs-fsck`, and memory/ACPI marker diagnostics |
