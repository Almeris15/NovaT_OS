# NovaT_OS Driver Development Guide

**Last Updated:** September 4, 2026

---

## Overview

NovaT_OS uses a **modular driver architecture** with three main categories:

| Type | Examples | Interface |
| ------ | ---------- | ----------- |
| **Block** | ATA/IDE, (future: NVMe, virtio-blk) | `block_ops_t` |
| **Character** | Keyboard, serial, /dev/* | `devfs` + direct callbacks |
| **Filesystem** | Btrfs, MemFS, DevFS | `vfs_ops_t` |

All drivers are **statically linked** into the kernel.

---

## 1. Block Device Driver

### Interface (`kernel/block.h`)

```c
typedef struct {
    int (*read)(uint32_t lba, uint16_t count, void* buffer);
    int (*write)(uint32_t lba, uint16_t count, const void* buffer);
    uint64_t (*get_size)(void);      // Returns sector count
    int (*sync)(void);               // Flush caches
} block_ops_t;
```

### Registration

```c
// In driver init (e.g., ata_init()):
block_ops_t ops = {
    .read = ata_ops_read,
    .write = ata_ops_write,
    .get_size = ata_ops_size,
    .sync = ata_ops_sync
};
block_register("ata0", &ops, 512);  // 512-byte sectors
```

### Usage from Filesystem

```c
// Btrfs reads via block cache:
block_cache_read("ata0", lba, buffer);

// Or direct (bypasses cache):
block_read("ata0", lba, count, buffer);
```

### ATA Driver Reference (`kernel/drivers/ata.c`)

#### Key Functions

```c
void ata_init(void);                          // Probe + identify
int ata_read_sectors(uint32_t lba, uint16_t count, void* buf);
int ata_write_sectors(uint32_t lba, uint16_t count, const void* buf);
int ata_dma_init(void);                       // PCI + BMIDE setup
int ata_read_dma(uint32_t lba, uint16_t count, void* buf);
int ata_write_dma(uint32_t lba, uint16_t count, const void* buf);
```

#### Adding a New Block Driver

1. Create `kernel/drivers/myblk.c`
2. Implement `block_ops_t` callbacks
3. Call `block_register("myblk", &ops, sector_size)` in init
4. Add to `Makefile` C_SOURCES
5. Initialize in `kernel.c` before filesystem mount

---

## 2. Character Device Driver

### DevFS Interface (`kernel/fs/devfs.h`)

```c
typedef enum {
    DEV_NULL, DEV_ZERO, DEV_RANDOM, DEV_URANDOM,
    DEV_TTY, DEV_FB
} devfs_type_t;

void devfs_init(void);
int devfs_register(const char* name, devfs_type_t type, int minor);
int devfs_read(const char* path, void* buffer, uint32_t size);
int devfs_write(const char* path, const void* buffer, uint32_t size);
int devfs_is_device(const char* path);
```

### Standard Device Types

| Type | Path | Read | Write |
| ------ | ------ | ------ | ------- |
| `DEV_NULL` | `/dev/null` | EOF | Discard |
| `DEV_ZERO` | `/dev/zero` | Zeros | Discard |
| `DEV_RANDOM` | `/dev/random` | Entropy (blocking) | Add entropy |
| `DEV_URANDOM` | `/dev/urandom` | PRNG (non-blocking) | Discard |
| `DEV_TTY` | `/dev/ttyN` | Keyboard (active VT) | Console (active VT) |
| `DEV_FB` | `/dev/fb` | Not impl | Framebuffer |

### Adding a Custom Character Device

```c
// In devfs_init() or later:
devfs_register("mydev", DEV_CHAR, 0);

// Implement read/write in devfs.c switch:
case DEV_CHAR:
    // Custom logic based on minor number
    break;
```

### Direct Character Driver (Keyboard Example)

#### IRQ Handler (`kernel/keyboard.c`)

```c
uint64_t keyboard_handler(void* frame_ptr) {
    outb(0x20, 0x20);           // EOI to PIC
    uint8_t scancode = inb(0x60);
    // ... process scancode ...
    // Add to input buffer
    // Feed entropy
    devfs_collect_keyboard_entropy(scancode);
    return 0;
}
```

#### Registration (`kernel/kernel.c`)

```c
idt_install_irq(1, keyboard_handler);  // IRQ1 → vector 33
```

### Timer Driver (`kernel/timer.c`)

```c
void timer_init(void) {
    // Program PIT for 100Hz
    outb(0x43, 0x34);
    outb(0x40, 11932 & 0xFF);
    outb(0x40, 11932 >> 8);
    // Unmask IRQ0
    uint8_t imr = inb(0x21);
    imr &= ~0x01;
    outb(0x21, imr);
}

uint64_t timer_handler(void* frame_ptr) {
    outb(0x20, 0x20);  // EOI
    ticks++;
    // Collect entropy
    devfs_collect_timer_entropy();
    // Call scheduler
    return scheduler_tick((irq_frame_t*)frame_ptr);
}
```

---

## 3. Filesystem Driver

### VFS Operations (`kernel/fs/vfs.h`)

```c
typedef struct {
    int (*mount)(const char* device);
    int (*unmount)(void);
    int (*open)(const char* path);
    int (*close)(int fd);
    int (*read)(int fd, void* buffer, uint32_t size);
    int (*write)(int fd, const void* buffer, uint32_t size);
    int (*stat)(const char* path, vfs_stat_t* stat);
    int (*readdir)(const char* path);
    int (*mkdir)(const char* path, uint32_t mode);
    int (*rmdir)(const char* path);
    int (*unlink)(const char* path);
} vfs_ops_t;
```

### Registration

```c
// In btrfs_init():
vfs_ops_t btrfs_ops = {
    .mount = btrfs_mount,
    .open = btrfs_open,
    .read = btrfs_read,
    .write = btrfs_write,      // Phase 1: in-memory
    .stat = btrfs_stat,
    .readdir = btrfs_readdir,
    .mkdir = btrfs_mkdir,
    .rmdir = btrfs_rmdir,
    .unlink = btrfs_unlink,
};
vfs_register("btrfs", &btrfs_ops);
```

### MemFS (In-Memory FS)

Located in `kernel/fs/vfs.c`:

- Prefix: `/mem/`
- Supports: files, directories, read/write
- Backed by kernel heap
- No persistence

---

## 4. IRQ Handling

### PIC Setup (`kernel/pic.c`)

```c
void pic_remap(uint8_t master_offset, uint8_t slave_offset) {
    // Master at 0x20, Slave at 0x28
    // IRQ0-7 → vectors 0x20-0x27
    // IRQ8-15 → vectors 0x28-0x2F
}
```

### IDT Installation (`kernel/idt.c`)

```c
// All vectors use Interrupt Gate (0x8E)
for (int i = 0; i < 256; i++) {
    idt[i].flags = 0x8E;  // P=1, DPL=0, Type=0xE
    idt[i].selector = 0x08;
}
```

### IRQ Handler Template

See **[ARCHITECTURE.md §3](../ARCHITECTURE.md#3-interrupt--exception-flow)** for the complete interrupt/exception flow and stack layout.

```c
// In idt.asm - stub for each IRQ
isr_stub_32:  // IRQ0
    push qword 0
    push qword 32
    jmp irq_common

// Common handler (176 bytes, 16-byte aligned)
irq_common:
    push rax ... r15          // Save all registers
    mov rdi, [rsp+120]        // Get vector
    sub rdi, 32               // Convert to IRQ 0-15
    // Call registered handler from irq_handlers[]
    lea rax, [rel irq_handlers]
    mov rax, [rax + rdi*8]
    test rax, rax
    jz .no_handler
    mov rdi, rsp              // Pass frame pointer
    call rax                  // Handler returns new RSP or 0
    test rax, rax
    jz .no_switch
    mov rsp, rax
.no_switch:
.no_handler:
    pop r15 ... rax           // Restore registers
    add rsp, 16               // Clean up stub pushes
    iretq
```

Note: IST1 is used for Double Fault (vector 8) to prevent triple faults. All vectors use Interrupt Gate (0x8E).

### Registering IRQ Handler

```c
// In kernel.c after IDT init:
idt_install_irq(0, timer_handler);    // IRQ0 → timer + scheduler
idt_install_irq(1, keyboard_handler); // IRQ1 → keyboard
// DMA completion IRQs (ATA): IRQ14/15 — not yet hooked
```

---

## 5. DMA Driver (Bus Master IDE)

### PCI Discovery (`kernel/pci.c`)

```c
int pci_find_device(uint8_t class, uint8_t subclass, 
                    uint8_t* bus, uint8_t* dev, uint8_t* func);

uint16_t pci_get_bmide_base(uint8_t bus, uint8_t dev, uint8_t func);
// Returns BAR4 (I/O space) for Bus Master IDE
```

### BMIDE Registers

| Offset | Register | Description |
| -------- | ---------- | ------------- |
| 0x00 | Command | Start/Stop, Read/Write |
| 0x02 | Status | Active, Error, Interrupt |
| 0x04 | PRD Table Addr | Physical address of PRD table |

### PRD (Physical Region Descriptor)

```c
// 8 bytes per entry, max 64 entries
struct PRD {
    uint32_t phys_addr;   // Physical buffer address
    uint16_t byte_count;  // Bytes (0 = 65536)
    uint16_t flags;       // Bit 15 = EOT (end of table)
};
```

### DMA Initialization (`kernel/drivers/ata.c`)

```c
int ata_dma_init(void) {
    // 1. Find IDE controller on PCI (class=0x01, subclass=0x01)
    // 2. Enable bus mastering in PCI command register
    // 3. Read BMIDE base from BAR4
    // 4. Allocate PRD table (4KB page, aligned)
    // 5. Write PRD table address to BMIDE
    // 6. Verify drive DMA capability (status & 0x20)
    use_dma = 1;
    return 0;
}
```

### DMA Transfer

```c
// Build PRD from buffer
void ata_build_prd(void* buffer, uint32_t count) {
    uint64_t phys = (uint64_t)buffer - KERNEL_BASE;
    // Split into 64KB max chunks, 4KB aligned
    // Write PRD entries
}

// Start DMA
outb(bmide_base + 0, 0x01);        // Start + read from device
// or
outb(bmide_base + 0, 0x09);        // Start + write to device

// Wait for completion
while (!(inb(bmide_base + 2) & 0x04)) ;  // Wait for interrupt bit
```

---

## 6. Driver Initialization Order

See **[ARCHITECTURE.md §2](../ARCHITECTURE.md#2-boot-flow)** for the complete `kmain_init()` boot sequence.

Driver-specific registration order within `kmain_init()`:

1. `block_cache_init()` → `block_init()` → `ata_init()` → `ata_register_block_device("ata0")`
2. `idt_install_irq(0, timer_handler)` → `idt_install_irq(1, keyboard_handler)` (before timer_init)
3. `timer_init()` unmasks IRQ0
4. `btrfs_init()` → `devfs_init()` (after heap and block layer ready)

---

## 7. Adding a New Driver Checklist

### Block Driver

- [ ] Implement `block_ops_t` (read, write, get_size, sync)
- [ ] Handle sector size (typically 512 bytes)
- [ ] Call `block_register()` in init
- [ ] Add to `Makefile` C_SOURCES
- [ ] Initialize before filesystem mount

### Character Device

- [ ] Choose devfs type or add new type
- [ ] Implement read/write in devfs.c or separate file
- [ ] Register with `devfs_register()`
- [ ] If IRQ-driven: install IRQ handler via `idt_install_irq()`

### Filesystem

- [ ] Implement `vfs_ops_t` callbacks
- [ ] Register with `vfs_register()`
- [ ] Handle VFS path routing (prefix matching)

### DMA Driver

- [ ] PCI discovery for controller
- [ ] BMIDE base from BAR
- [ ] PRD table allocation (page-aligned)
- [ ] PRD building from scatter-gather buffers
- [ ] Interrupt or polling completion

---

## 8. Debugging Drivers

### Serial Breadcrumbs

```c
// Single byte to COM1 (0x3F8) - works even during crashes
__asm__ __volatile__("mov $0x3F8, %%dx; mov $'X', %%al; out %%al, %%dx" ::: "dx", "al");
```

### Serial Printf

```c
serial_printf("[mydrv] Status: 0x%x, count: %d\n", status, count);
```

### QEMU Debug Flags

```bash
# Log all I/O port accesses
qemu-system-x86_64 -d in_asm,out_asm ...

# Log interrupts
qemu-system-x86_64 -d int,cpu_reset ...

# Log PCI config accesses
qemu-system-x86_64 -d pci ...
```

### GDB

```bash
make debug
# In GDB:
(gdb) break mydrv_init
(gdb) continue
(gdb) watch *0x12345678  // Watch memory address
```

---

## 9. Example: Minimal Character Driver

### `kernel/drivers/mychar.c`

```c
#include "mychar.h"
#include "../serial.h"
#include "../devfs.h"

static char mychar_buffer[256];
static int mychar_len = 0;

int mychar_read(const char* path, void* buffer, uint32_t size) {
    int to_copy = (mychar_len < size) ? mychar_len : size;
    memcpy(buffer, mychar_buffer, to_copy);
    mychar_len = 0;  // Consume on read
    return to_copy;
}

int mychar_write(const char* path, const void* buffer, uint32_t size) {
    int to_copy = (size < 256) ? size : 256;
    memcpy(mychar_buffer, buffer, to_copy);
    mychar_len = to_copy;
    serial_printf("[mychar] Wrote %d bytes\n", to_copy);
    return to_copy;
}

void mychar_init(void) {
    // Register as custom character device
    devfs_register("mychar", DEV_CHAR, 0);
    serial_puts("[mychar] Initialized\n");
}
```

### `kernel/drivers/mychar.h`

```c
#ifndef _MYCHAR_H
#define _MYCHAR_H
void mychar_init(void);
#endif
```

### Integration

```c
// In kernel.c kmain():
#include "drivers/mychar.h"
...
mychar_init();  // After devfs_init()
```

---

## 10. Revision History

| Date | Changes |
| ---- | ------- |
| 2026-09-04 | Updated: IRQ section references ARCHITECTURE.md; simplified init order; added IST1 note; updated IRQ handler template |
| 2026-09-02 | Initial driver development guide |
