#include <drivers/ata.h>
#include <drivers/serial.h>
#include <drivers/block.h>
#include <drivers/pci.h>
#include <mm/heap.h>
#include <mm/paging.h>
#include <mm/vmm.h>
#include <lib/string.h>
#include <task/io_lock.h>

#define ATA_MAX_DRIVES 4
#define ATA_TIMEOUT    1000000
#define ATA_DMA_TIMEOUT 10000000

typedef struct {
    uint16_t io_base;
    uint16_t ctrl_base;
    uint16_t bmide_offset;
    uint8_t channel;
    uint8_t drive;
    uint8_t present;
    uint8_t lba48;
    uint8_t dma;
    uint8_t dma_cap;
    uint64_t sectors;
    int index;
    char name[8];
} ata_drive_t;

static ata_drive_t drive_slots[ATA_MAX_DRIVES];
static ata_drive_t* drives[ATA_MAX_DRIVES];
static int drive_count = 0;
static ata_mode_t transfer_mode = ATA_MODE_AUTO;

static uint16_t bmide_base = 0;
static uint64_t prd_phys = 0;
static uint8_t* prd_virt = NULL;

static inline void outb(uint16_t port, uint8_t value) {
    __asm__ __volatile__("outb %0, %1" : : "a"(value), "Nd"(port));
}

static inline uint8_t inb(uint16_t port) {
    uint8_t value;
    __asm__ __volatile__("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static inline void outw(uint16_t port, uint16_t value) {
    __asm__ __volatile__("outw %0, %1" : : "a"(value), "Nd"(port));
}

static inline uint16_t inw(uint16_t port) {
    uint16_t value;
    __asm__ __volatile__("inw %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static inline void outl(uint16_t port, uint32_t value) {
    __asm__ __volatile__("outl %0, %1" : : "a"(value), "Nd"(port));
}

static inline void insw(uint16_t port, void* buffer, uint32_t words) {
    __asm__ __volatile__("cld; rep insw"
                         : "+D"(buffer), "+c"(words)
                         : "d"(port)
                         : "memory");
}

static inline void outsw(uint16_t port, const void* buffer, uint32_t words) {
    __asm__ __volatile__("cld; rep outsw"
                         : "+S"(buffer), "+c"(words)
                         : "d"(port)
                         : "memory");
}

/* 400 ns settle time after a drive/head write. */
static void ata_400ns(ata_drive_t* d) {
    for (int i = 0; i < 4; i++) {
        (void)inb(d->ctrl_base);
    }
}

static uint8_t ata_status(ata_drive_t* d) {
    return inb(d->io_base + ATA_REG_STATUS);
}

static int ata_wait_not_busy(ata_drive_t* d, int limit) {
    while (limit-- > 0) {
        uint8_t status = ata_status(d);
        if (status == 0xFF) return -1;
        if (!(status & ATA_STATUS_BSY)) return 0;
    }
    return -1;
}

static int ata_wait_ready(ata_drive_t* d) {
    for (int i = 0; i < ATA_TIMEOUT; i++) {
        uint8_t status = ata_status(d);
        if (status == 0xFF) return -1;
        if (!(status & ATA_STATUS_BSY)) {
            if (status & (ATA_STATUS_ERR | ATA_STATUS_DF)) return -1;
            if (status & ATA_STATUS_RDY) return 0;
        }
    }
    serial_printf("[ata] %s: timeout waiting for ready\n", d->name);
    return -1;
}

static int ata_wait_drq(ata_drive_t* d) {
    for (int i = 0; i < ATA_TIMEOUT; i++) {
        uint8_t status = ata_status(d);
        if (status == 0xFF) return -1;
        if (!(status & ATA_STATUS_BSY)) {
            if (status & (ATA_STATUS_ERR | ATA_STATUS_DF)) {
                serial_printf("[ata] %s: error=%x status=%x\n",
                              d->name, inb(d->io_base + ATA_REG_ERROR), status);
                return -1;
            }
            if (status & ATA_STATUS_DRQ) return 0;
        }
    }
    serial_printf("[ata] %s: timeout waiting for data\n", d->name);
    return -1;
}

static void ata_select(ata_drive_t* d, uint32_t lba) {
    uint8_t head;
    if (d->lba48) {
        head = 0x40 | (uint8_t)(d->drive << 4);
    } else {
        head = 0xE0 | (uint8_t)(d->drive << 4) | (uint8_t)((lba >> 24) & 0x0F);
    }
    outb(d->io_base + ATA_REG_DEVICE, head);
    ata_400ns(d);
}

static void ata_program_lba48(ata_drive_t* d, uint32_t lba, uint16_t count) {
    outb(d->io_base + ATA_REG_COUNT, (uint8_t)(count >> 8));
    outb(d->io_base + ATA_REG_LBA_LOW, (uint8_t)((uint64_t)lba >> 24));
    outb(d->io_base + ATA_REG_LBA_MID, (uint8_t)((uint64_t)lba >> 32));
    outb(d->io_base + ATA_REG_LBA_HIGH, (uint8_t)((uint64_t)lba >> 40));
    outb(d->io_base + ATA_REG_COUNT, (uint8_t)(count & 0xFF));
    outb(d->io_base + ATA_REG_LBA_LOW, (uint8_t)(lba & 0xFF));
    outb(d->io_base + ATA_REG_LBA_MID, (uint8_t)((lba >> 8) & 0xFF));
    outb(d->io_base + ATA_REG_LBA_HIGH, (uint8_t)((lba >> 16) & 0xFF));
}

static void ata_program_lba28(ata_drive_t* d, uint32_t lba, uint16_t count) {
    outb(d->io_base + ATA_REG_COUNT, (uint8_t)(count & 0xFF));
    outb(d->io_base + ATA_REG_LBA_LOW, (uint8_t)(lba & 0xFF));
    outb(d->io_base + ATA_REG_LBA_MID, (uint8_t)((lba >> 8) & 0xFF));
    outb(d->io_base + ATA_REG_LBA_HIGH, (uint8_t)((lba >> 16) & 0xFF));
}

static int ata_probe(ata_drive_t* d) {
    /* Disable device interrupts; the driver polls. */
    outb(d->ctrl_base, 0x02);

    outb(d->io_base + ATA_REG_DEVICE, 0xA0 | (uint8_t)(d->drive << 4));
    ata_400ns(d);

    uint8_t status = ata_status(d);
    if (status == 0x00 || status == 0xFF) {
        return 0;
    }

    /* Select settles first: a command issued while the drive is still busy
     * is ignored, so wait for the newly selected unit before IDENTIFY. */
    if (ata_wait_not_busy(d, ATA_TIMEOUT) != 0) return 0;

    outb(d->io_base + ATA_REG_COUNT, 0);
    outb(d->io_base + ATA_REG_LBA_LOW, 0);
    outb(d->io_base + ATA_REG_LBA_MID, 0);
    outb(d->io_base + ATA_REG_LBA_HIGH, 0);
    outb(d->io_base + ATA_REG_COMMAND, ATA_CMD_IDENTIFY);

    status = ata_status(d);
    if (status == 0x00 || status == 0xFF) {
        return 0;
    }

    if (ata_wait_not_busy(d, ATA_TIMEOUT) != 0) return 0;

    uint8_t mid = inb(d->io_base + ATA_REG_LBA_MID);
    uint8_t high = inb(d->io_base + ATA_REG_LBA_HIGH);
    status = ata_status(d);
    if (status & (ATA_STATUS_ERR | ATA_STATUS_DF)) return 0;
    if (mid != 0 || high != 0) return 0; /* Not an ATA device. */

    if (ata_wait_drq(d) != 0) return 0;

    uint16_t identify[256];
    insw(d->io_base + ATA_REG_DATA, identify, 256);

    d->lba48 = ((identify[83] & 0x0400) && (identify[86] & 0x0400)) ? 1 : 0;
    d->dma_cap = (identify[49] & 0x0200) ? 1 : 0;
    if (d->lba48) {
        d->sectors = ((uint64_t)identify[103] << 48) |
                     ((uint64_t)identify[102] << 32) |
                     ((uint64_t)identify[101] << 16) |
                     (uint64_t)identify[100];
    } else {
        d->sectors = ((uint32_t)identify[61] << 16) | identify[60];
    }

    if (d->sectors == 0) return 0;

    d->present = 1;
    return 1;
}

int ata_dma_init(void) {
    io_lock();
    uint8_t bus, device, func;
    if (pci_find_device(PCI_CLASS_STORAGE, 0x01,
                        &bus, &device, &func) != 0) {
        serial_puts("[ata] No IDE controller found on PCI\n");
        io_unlock();
        return -1;
    }

    pci_enable_bus_master(bus, device, func);
    bmide_base = pci_get_bmide_base(bus, device, func);
    if (!bmide_base) {
        serial_puts("[ata] BMIDE base address not found\n");
        io_unlock();
        return -1;
    }

    /* Reuse the table across re-initialisation; ata_init() can run again on
     * a rescan, and allocating a second frame would leak the first. */
    if (!prd_phys) {
        prd_phys = paging_alloc_frame();
        if (!prd_phys) {
            serial_puts("[ata] Failed to allocate PRD table frame\n");
            io_unlock();
            return -1;
        }
    }
    prd_virt = (uint8_t*)(prd_phys + KERNEL_BASE);
    memset(prd_virt, 0, 4096);

    serial_printf("[ata] BMIDE base=%x PRD=%llx\n",
                  bmide_base, (unsigned long long)prd_phys);

    for (int i = 0; i < drive_count; i++) {
        ata_drive_t* d = drives[i];
        d->dma = d->dma_cap;
        outb(d->ctrl_base, 0x02); /* clear pending interrupt */
        serial_printf("[ata] %s DMA %s\n", d->name, d->dma ? "available" : "unavailable");
    }

    io_unlock();
    return 0;
}

int ata_init(void) {
    io_lock();
    memset(drive_slots, 0, sizeof(drive_slots));
    memset(drives, 0, sizeof(drives));
    drive_count = 0;
    bmide_base = 0;
    /* Keep prd_phys/prd_virt: the table frame is reused, not reallocated. */
    transfer_mode = ATA_MODE_AUTO;

    if (STORAGE_ABSENT) {
        serial_puts("[ata] storage absent (STORAGE_ABSENT=1), skipping IDENTIFY\n");
        io_unlock();
        return 0;
    }

    serial_puts("[ata] Probing ATA channels\n");

    for (int channel = 0; channel < 2; channel++) {
        for (int unit = 0; unit < 2; unit++) {
            ata_drive_t* d = &drive_slots[channel * 2 + unit];
            d->channel = (uint8_t)channel;
            d->drive = (uint8_t)unit;
            d->io_base = (channel == 0) ? ATA_PRIMARY_DATA : ATA_SECONDARY_DATA;
            d->ctrl_base = (channel == 0) ? ATA_PRIMARY_CONTROL : ATA_SECONDARY_CONTROL;
            d->bmide_offset = (uint16_t)(channel == 0 ? 0 : 8);

            if (!ata_probe(d)) {
                continue;
            }

            d->name[0] = 'a';
            d->name[1] = 't';
            d->name[2] = 'a';
            d->name[3] = (char)('0' + drive_count);
            d->name[4] = '\0';
            d->index = drive_count;
            drives[drive_count++] = d;

            serial_printf("[ata] %s: %llu sectors (%s) channel=%d unit=%d\n",
                          d->name,
                          (unsigned long long)d->sectors,
                          d->lba48 ? "LBA48" : "LBA28",
                          channel, unit);
        }
    }

    if (drive_count == 0) {
        serial_puts("[ata] No ATA drives found\n");
        io_unlock();
        return 0;
    }

    ata_dma_init();

    int rc = drive_count;
    io_unlock();
    return rc;
}

void ata_set_mode(ata_mode_t mode) {
    transfer_mode = mode;
}

ata_mode_t ata_get_mode(void) {
    return transfer_mode;
}

int ata_get_drive_count(void) {
    return drive_count;
}

const char* ata_get_drive_name(int index) {
    if (index < 0 || index >= drive_count) return NULL;
    return drives[index]->name;
}

uint64_t ata_get_drive_sectors(int index) {
    if (index < 0 || index >= drive_count) return 0;
    return drives[index]->sectors;
}

uint64_t ata_get_sector_count(int index) {
    return ata_get_drive_sectors(index);
}

static int ata_pio_read(ata_drive_t* d, uint32_t lba, uint16_t count, void* buffer) {
    if (count == 0 || count > 256) return -1;
    if (!d->lba48 && ((uint64_t)lba + count) > (1ULL << 28)) return -1;
    if ((uint64_t)lba + count > d->sectors) return -1;

    ata_select(d, lba);
    if (ata_wait_ready(d) != 0) return -1;

    if (d->lba48) {
        ata_program_lba48(d, lba, count);
        outb(d->io_base + ATA_REG_COMMAND, ATA_CMD_READ_SECTORS_EXT);
    } else {
        ata_program_lba28(d, lba, count);
        outb(d->io_base + ATA_REG_COMMAND, ATA_CMD_READ_SECTORS);
    }

    uint16_t* out = (uint16_t*)buffer;
    for (uint16_t sector = 0; sector < count; sector++) {
        if (ata_wait_drq(d) != 0) return -1;
        insw(d->io_base + ATA_REG_DATA, out + sector * 256, 256);
    }
    return count;
}

static int ata_pio_write(ata_drive_t* d, uint32_t lba, uint16_t count, const void* buffer) {
    if (count == 0 || count > 256) return -1;
    if (!d->lba48 && ((uint64_t)lba + count) > (1ULL << 28)) return -1;
    if ((uint64_t)lba + count > d->sectors) return -1;

    ata_select(d, lba);
    if (ata_wait_ready(d) != 0) return -1;

    if (d->lba48) {
        ata_program_lba48(d, lba, count);
        outb(d->io_base + ATA_REG_COMMAND, ATA_CMD_WRITE_SECTORS_EXT);
    } else {
        ata_program_lba28(d, lba, count);
        outb(d->io_base + ATA_REG_COMMAND, ATA_CMD_WRITE_SECTORS);
    }

    const uint16_t* in = (const uint16_t*)buffer;
    for (uint16_t sector = 0; sector < count; sector++) {
        if (ata_wait_drq(d) != 0) return -1;
        outsw(d->io_base + ATA_REG_DATA, in + sector * 256, 256);
    }

    /* Flush the drive's write cache so the data reaches the medium. */
    outb(d->io_base + ATA_REG_COMMAND,
         d->lba48 ? ATA_CMD_FLUSH_CACHE_EXT : ATA_CMD_FLUSH_CACHE);
    if (ata_wait_ready(d) != 0) return -1;
    return count;
}

static int ata_build_prd(void* buffer, uint16_t count) {
    if (!prd_virt) return -1;

    page_table_t* pt = vmm_get_current_page_table();
    if (!pt) return -1;

    uint64_t vaddr = (uint64_t)buffer;
    uint32_t remaining = (uint32_t)count * 512U;
    int entries = 0;
    uint32_t* prd = (uint32_t*)prd_virt;

    memset(prd_virt, 0, 4096);

    while (remaining > 0 && entries < 64) {
        uint32_t page_offset = (uint32_t)(vaddr & 0xFFF);
        uint32_t chunk = 4096U - page_offset;
        if (chunk > remaining) chunk = remaining;

        uint64_t paddr = vmm_get_physical(pt, vaddr);
        if (paddr == 0) {
            serial_puts("[ata] PRD translation failed\n");
            return -1;
        }

        /* Bus-master IDE PRD entries carry a 32-bit physical address; a
         * buffer above 4 GiB cannot be described, so fail instead of
         * silently truncating and corrupting unrelated memory. */
        if (paddr + chunk > 0x100000000ULL) {
            serial_puts("[ata] PRD address above 4 GiB\n");
            return -1;
        }

        prd[entries * 2] = (uint32_t)paddr;
        prd[entries * 2 + 1] = (uint32_t)chunk; /* EOT set below on the last entry */

        vaddr += chunk;
        remaining -= chunk;
        entries++;
    }

    if (remaining != 0 || entries == 0) {
        serial_puts("[ata] PRD table overflow\n");
        return -1;
    }

    prd[(entries - 1) * 2 + 1] |= 0x80000000; /* End of table (bit 31 of the size word) */
    return 0;
}

static int ata_wait_dma(ata_drive_t* d) {
    uint16_t bm = bmide_base + d->bmide_offset;

    for (int i = 0; i < ATA_DMA_TIMEOUT; i++) {
        uint8_t status = inb(bm + BMIDE_STATUS_REG);
        if (status & BMIDE_STATUS_ERROR) {
            serial_printf("[ata] %s: DMA error status=%x\n", d->name, status);
            outb(bm + BMIDE_STATUS_REG, BMIDE_STATUS_ERROR | BMIDE_STATUS_INTERRUPT);
            return -1;
        }
        if (!(status & BMIDE_STATUS_ACTIVE)) {
            /* The bus-master channel can drop ACTIVE before the drive has
             * finished with the command, so completion also requires the
             * drive to have dropped BSY and reported no error. */
            uint8_t drive_status = ata_status(d);
            if (drive_status & ATA_STATUS_BSY) continue;
            if (drive_status & (ATA_STATUS_ERR | ATA_STATUS_DF)) {
                serial_printf("[ata] %s: DMA drive error=%x status=%x\n",
                              d->name, inb(d->io_base + ATA_REG_ERROR), drive_status);
                outb(bm + BMIDE_STATUS_REG, BMIDE_STATUS_ERROR | BMIDE_STATUS_INTERRUPT);
                return -1;
            }
            outb(bm + BMIDE_STATUS_REG, BMIDE_STATUS_ERROR | BMIDE_STATUS_INTERRUPT);
            return 0;
        }
    }

    serial_printf("[ata] %s: DMA timeout\n", d->name);
    outb(bm + BMIDE_STATUS_REG, BMIDE_STATUS_ERROR | BMIDE_STATUS_INTERRUPT);
    return -1;
}

static int ata_dma_transfer_inner(ata_drive_t* d, uint32_t lba, uint16_t count,
                                  void* buffer, int write) {
    if (ata_build_prd(buffer, count) != 0) return -1;

    uint16_t bm = bmide_base + d->bmide_offset;
    outb(bm + BMIDE_STATUS_REG, BMIDE_STATUS_ERROR | BMIDE_STATUS_INTERRUPT);
    outl(bm + BMIDE_PRD_ADDR_REG, (uint32_t)prd_phys);

    ata_select(d, lba);
    if (ata_wait_ready(d) != 0) return -1;

    if (d->lba48) {
        ata_program_lba48(d, lba, count);
        outb(d->io_base + ATA_REG_COMMAND,
             write ? ATA_CMD_WRITE_DMA_EXT : ATA_CMD_READ_DMA_EXT);
    } else {
        ata_program_lba28(d, lba, count);
        outb(d->io_base + ATA_REG_COMMAND,
             write ? ATA_CMD_WRITE_DMA : ATA_CMD_READ_DMA);
    }

    outb(bm + BMIDE_CMD_REG, BMIDE_CMD_START_STOP |
         (write ? BMIDE_CMD_READ_WRITE : 0));

    if (ata_wait_dma(d) != 0) {
        outb(bm + BMIDE_CMD_REG, 0);
        return -1;
    }
    outb(bm + BMIDE_CMD_REG, 0);

    if (write) {
        outb(d->io_base + ATA_REG_COMMAND,
             d->lba48 ? ATA_CMD_FLUSH_CACHE_EXT : ATA_CMD_FLUSH_CACHE);
        if (ata_wait_ready(d) != 0) return -1;
    }

    return count;
}

static int ata_dma_transfer(ata_drive_t* d, uint32_t lba, uint16_t count,
                            void* buffer, int write) {
    if (!d->dma || !bmide_base || !prd_phys) return -1;
    if (count == 0 || count > 256) return -1;
    if (!d->lba48 && ((uint64_t)lba + count) > (1ULL << 28)) return -1;
    if ((uint64_t)lba + count > d->sectors) return -1;

    /* PRD addresses and lengths must be word aligned. Bounce odd buffers
     * through an aligned staging area so callers can pass any pointer. */
    void* dma_buffer = buffer;
    uint8_t* bounce = NULL;
    uint32_t bytes = (uint32_t)count * 512U;

    if ((uintptr_t)buffer & 0x1) {
        bounce = (uint8_t*)malloc(bytes);
        if (!bounce) return -1;
        if (write) memcpy(bounce, buffer, bytes);
        dma_buffer = bounce;
    }

    int rc = ata_dma_transfer_inner(d, lba, count, dma_buffer, write);

    if (bounce) {
        if (rc > 0 && !write) memcpy(buffer, bounce, bytes);
        free(bounce);
    }
    return rc;
}

int ata_read_pio(int index, uint32_t lba, uint16_t count, void* buffer) {
    if (index < 0 || index >= drive_count) return -1;
    io_lock();
    int rc = ata_pio_read(drives[index], lba, count, buffer);
    io_unlock();
    return rc;
}

int ata_write_pio(int index, uint32_t lba, uint16_t count, const void* buffer) {
    if (index < 0 || index >= drive_count) return -1;
    io_lock();
    int rc = ata_pio_write(drives[index], lba, count, buffer);
    io_unlock();
    return rc;
}

int ata_read_dma(int index, uint32_t lba, uint16_t count, void* buffer) {
    if (index < 0 || index >= drive_count) return -1;
    io_lock();
    int rc = ata_dma_transfer(drives[index], lba, count, buffer, 0);
    io_unlock();
    return rc;
}

int ata_write_dma(int index, uint32_t lba, uint16_t count, const void* buffer) {
    if (index < 0 || index >= drive_count) return -1;
    io_lock();
    int rc = ata_dma_transfer(drives[index], lba, count, (void*)buffer, 1);
    io_unlock();
    return rc;
}

int ata_flush(int index) {
    if (index < 0 || index >= drive_count) return -1;
    io_lock();
    ata_drive_t* d = drives[index];
    ata_select(d, 0);
    if (ata_wait_ready(d) != 0) { io_unlock(); return -1; }
    outb(d->io_base + ATA_REG_COMMAND,
         d->lba48 ? ATA_CMD_FLUSH_CACHE_EXT : ATA_CMD_FLUSH_CACHE);
    int rc = ata_wait_ready(d);
    io_unlock();
    return rc;
}

static int ata_transfer_chunks(ata_drive_t* d, int index, uint32_t lba,
                               uint16_t count, void* buffer, int write) {
    if (!d || count == 0) return -1;
    if ((uint64_t)lba + count > d->sectors) return -1;
    /* The block layer uses 32-bit LBAs; reject transfers that would wrap. */
    if ((uint64_t)lba + count > 0xFFFFFFFFULL) return -1;

    uint8_t* ptr = (uint8_t*)buffer;
    uint16_t done = 0;

    while (done < count) {
        uint16_t chunk = (uint16_t)(count - done);
        if (chunk > 256) chunk = 256;

        int rc = -1;
        if (transfer_mode == ATA_MODE_PIO) {
            rc = write ? ata_pio_write(d, lba + done, chunk, ptr)
                       : ata_pio_read(d, lba + done, chunk, ptr);
        } else if (transfer_mode == ATA_MODE_DMA) {
            if (!d->dma) return -1;
            rc = write ? ata_dma_transfer(d, lba + done, chunk, ptr, 1)
                       : ata_dma_transfer(d, lba + done, chunk, ptr, 0);
        } else {
            if (d->dma) {
                rc = write ? ata_dma_transfer(d, lba + done, chunk, ptr, 1)
                           : ata_dma_transfer(d, lba + done, chunk, ptr, 0);
            }
            if (rc <= 0) {
                rc = write ? ata_pio_write(d, lba + done, chunk, ptr)
                           : ata_pio_read(d, lba + done, chunk, ptr);
            }
        }

        if (rc <= 0) {
            serial_printf("[ata] %s: %s failed at lba=%u\n",
                          d->name, write ? "write" : "read", lba + done);
            return -1;
        }

        done = (uint16_t)(done + chunk);
        ptr += (uint32_t)chunk * 512U;
    }

    (void)index;
    return count;
}

int ata_read_sectors(int index, uint32_t lba, uint16_t count, void* buffer) {
    if (index < 0 || index >= drive_count) return -1;
    io_lock();
    int rc = ata_transfer_chunks(drives[index], index, lba, count, buffer, 0);
    io_unlock();
    return rc;
}

int ata_write_sectors(int index, uint32_t lba, uint16_t count, const void* buffer) {
    if (index < 0 || index >= drive_count) return -1;
    io_lock();
    int rc = ata_transfer_chunks(drives[index], index, lba, count, (void*)buffer, 1);
    io_unlock();
    return rc;
}

static int ata_ops_read(void* ctx, uint32_t lba, uint16_t count, void* buffer) {
    ata_drive_t* d = (ata_drive_t*)ctx;
    return ata_read_sectors(d->index, lba, count, buffer);
}

static int ata_ops_write(void* ctx, uint32_t lba, uint16_t count, const void* buffer) {
    ata_drive_t* d = (ata_drive_t*)ctx;
    return ata_write_sectors(d->index, lba, count, buffer);
}

static uint64_t ata_ops_size(void* ctx) {
    ata_drive_t* d = (ata_drive_t*)ctx;
    return d->sectors;
}

static int ata_ops_sync(void* ctx) {
    ata_drive_t* d = (ata_drive_t*)ctx;
    return ata_flush(d->index);
}

int ata_register_block_devices(void) {
    static block_ops_t ops = {
        .read = ata_ops_read,
        .write = ata_ops_write,
        .get_size = ata_ops_size,
        .sync = ata_ops_sync
    };

    int registered = 0;
    for (int i = 0; i < drive_count; i++) {
        if (block_register(drives[i]->name, &ops, drives[i], 512) == 0) {
            registered++;
        }
    }
    return registered;
}
