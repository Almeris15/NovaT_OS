#include <drivers/ata.h>
#include <drivers/serial.h>
#include <panic.h>
#include <drivers/block.h>
#include <mm/heap.h>
#include <drivers/pci.h>
#include <mm/paging.h>

static uint64_t disk_sector_count = 0;
static int use_lba48 = 0;  /* Flag: 1 if disk supports LBA48 */
static int use_dma = 0;    /* Flag: 1 if DMA is available */
static uint16_t bmide_base = 0;  /* Bus Master IDE base I/O port */
static uint8_t* prd_table = NULL;  /* Physical Region Descriptor table (virtual) */
static uint64_t prd_table_phys = 0;  /* Physical address of PRD table */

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

/* Wait for disk to be ready */
static void ata_wait_ready(void) {
    for (int i = 0; i < 30000; i++) {
        uint8_t status = inb(ATA_PRIMARY_STATUS);
        if ((status & ATA_STATUS_BSY) == 0 && (status & ATA_STATUS_RDY)) {
            return;
        }
        /* Small delay */
        __asm__ __volatile__("nop");
    }
    serial_puts("[ata] WARNING: Disk not ready\n");
}

/* Wait for data ready */
static int ata_wait_data(void) {
    for (int i = 0; i < 30000; i++) {
        uint8_t status = inb(ATA_PRIMARY_STATUS);
        if (status & ATA_STATUS_ERR) {
            serial_printf("[ata] Error: status=0x%x\n", status);
            return -1;
        }
        if (status & ATA_STATUS_DRQ) {
            return 0;  /* Data ready */
        }
        __asm__ __volatile__("nop");
    }
    serial_puts("[ata] ERROR: Timeout waiting for data\n");
    return -1;
}

void ata_init(void) {
    serial_puts("[ata] Initializing ATA controller\n");
    
    /* Reset controller */
    outb(ATA_PRIMARY_CONTROL, 0x04);
    for (volatile int i = 0; i < 1000; i++);
    outb(ATA_PRIMARY_CONTROL, 0x00);
    
    ata_wait_ready();
    
    /* Send identify command */
    outb(ATA_PRIMARY_HEAD, 0xA0);      /* Drive 0, LBA mode */
    outb(ATA_PRIMARY_SECTOR, 1);
    outb(ATA_PRIMARY_CYLINDER, 0);
    outb(ATA_PRIMARY_CYLINDER + 1, 0);
    outb(ATA_PRIMARY_STATUS, ATA_CMD_IDENTIFY);
    
    ata_wait_ready();
    
    if (inb(ATA_PRIMARY_STATUS) & ATA_STATUS_ERR) {
        serial_puts("[ata] IDENTIFY failed - no disk?\n");
        return;
    }
    
    /* Read identify data to get sector count */
    uint16_t buffer[256];
    for (int i = 0; i < 256; i++) {
        buffer[i] = inw(ATA_PRIMARY_DATA);
    }
    
    /* Check for LBA48 support (bit 10 of word 83) */
    if (buffer[83] & 0x0400) {
        use_lba48 = 1;
        /* Sector count at words 100-103 (LBA48) */
        disk_sector_count = ((uint64_t)buffer[103] << 48) |
                            ((uint64_t)buffer[102] << 32) |
                            ((uint64_t)buffer[101] << 16) |
                            ((uint64_t)buffer[100] << 0);
        serial_printf("[ata] LBA48 supported: ");
    } else {
        use_lba48 = 0;
        /* Fallback to LBA28 (words 60-61) */
        disk_sector_count = ((uint32_t)buffer[61] << 16) | buffer[60];
        serial_printf("[ata] LBA28 only: ");
    }
    
    serial_printf("Disk: %llu sectors (%.1f MB)\n",
                 disk_sector_count,
                 disk_sector_count / 2048.0f);
    
    /* Try to initialize DMA */
    ata_dma_init();
}

int ata_read_sectors(uint32_t lba, uint16_t count, void* buffer) {
    if (count == 0 || count > 256) {
        serial_printf("[ata] Invalid sector count: %d\n", count);
        return -1;
    }
    
    ata_wait_ready();
    
    if (use_lba48 && lba >= (1ULL << 28)) {
        /* LBA48 extended read command */
        /* Write sector count (low then high byte) */
        outb(ATA_PRIMARY_SECTOR, count & 0xFF);
        outb(ATA_PRIMARY_SECTOR, (count >> 8) & 0xFF);
        
        /* LBA address (extended then basic) */
        outb(ATA_PRIMARY_LBA_LOW, ((uint64_t)lba >> 40) & 0xFF);
        outb(ATA_PRIMARY_CYLINDER, ((uint64_t)lba >> 32) & 0xFF);
        outb(ATA_PRIMARY_CYLINDER + 1, (lba >> 24) & 0xFF);
        outb(ATA_PRIMARY_CYLINDER, (lba >> 16) & 0xFF);
        outb(ATA_PRIMARY_LBA_LOW, (lba >> 8) & 0xFF);
        outb(ATA_PRIMARY_CYLINDER, lba & 0xFF);
        
        /* Device select: 0xE0 = LBA mode, drive 0 */
        outb(ATA_PRIMARY_HEAD, 0xE0);
        
        /* Issue LBA48 read command */
        outb(ATA_PRIMARY_STATUS, ATA_CMD_READ_SECTORS_EXT);
        
        serial_printf("[ata] Reading %d sectors from LBA48 0x%llx\n", count, (uint64_t)lba);
    } else {
        /* LBA28 read command */
        outb(ATA_PRIMARY_SECTOR, count);
        outb(ATA_PRIMARY_LBA_LOW, lba & 0xFF);
        outb(ATA_PRIMARY_CYLINDER, (lba >> 8) & 0xFF);
        outb(ATA_PRIMARY_HEAD, 0xE0 | ((lba >> 24) & 0x0F));
        
        /* Issue LBA28 read command */
        outb(ATA_PRIMARY_STATUS, ATA_CMD_READ_SECTORS);
        
        serial_printf("[ata] Reading %d sectors from LBA28 0x%x\n", count, lba);
    }
    
    /* Read sectors */
    uint16_t* data = (uint16_t*)buffer;
    for (int sec = 0; sec < count; sec++) {
        if (ata_wait_data() != 0) {
            serial_printf("[ata] Read error at sector %d\n", lba + sec);
            return -1;
        }
        
        /* Read 256 words per sector (512 bytes / 2) */
        for (int i = 0; i < 256; i++) {
            data[sec * 256 + i] = inw(ATA_PRIMARY_DATA);
        }
    }
    
    return count;
}

int ata_write_sectors(uint32_t lba, uint16_t count, const void* buffer) {
    if (count == 0 || count > 256) {
        serial_printf("[ata] Invalid sector count: %d\n", count);
        return -1;
    }
    
    ata_wait_ready();
    
    if (use_lba48 && lba >= (1ULL << 28)) {
        /* LBA48 extended write command */
        /* Write sector count (low then high byte) */
        outb(ATA_PRIMARY_SECTOR, count & 0xFF);
        outb(ATA_PRIMARY_SECTOR, (count >> 8) & 0xFF);
        
        /* LBA address (extended then basic) */
        outb(ATA_PRIMARY_SECTOR, (count >> 8) & 0xFF);
        outb(ATA_PRIMARY_SECTOR, count & 0xFF);
        outb(ATA_PRIMARY_LBA_LOW, ((uint64_t)lba >> 40) & 0xFF);
        outb(ATA_PRIMARY_CYLINDER, ((uint64_t)lba >> 32) & 0xFF);
        outb(ATA_PRIMARY_CYLINDER + 1, (lba >> 24) & 0xFF);
        outb(ATA_PRIMARY_CYLINDER, (lba >> 16) & 0xFF);
        outb(ATA_PRIMARY_LBA_LOW, (lba >> 8) & 0xFF);
        outb(ATA_PRIMARY_CYLINDER, lba & 0xFF);
        
        /* Device select: 0xE0 = LBA mode, drive 0 */
        outb(ATA_PRIMARY_HEAD, 0xE0);
        
        /* Issue LBA48 write command */
        outb(ATA_PRIMARY_STATUS, ATA_CMD_WRITE_SECTORS_EXT);
        
        serial_printf("[ata] Writing %d sectors to LBA48 0x%llx\n", count, (uint64_t)lba);
    } else {
        /* LBA28 write command */
        outb(ATA_PRIMARY_SECTOR, count);
        outb(ATA_PRIMARY_LBA_LOW, lba & 0xFF);
        outb(ATA_PRIMARY_CYLINDER, (lba >> 8) & 0xFF);
        outb(ATA_PRIMARY_HEAD, 0xE0 | ((lba >> 24) & 0x0F));
        
        /* Issue LBA28 write command */
        outb(ATA_PRIMARY_STATUS, ATA_CMD_WRITE_SECTORS);
        
        serial_printf("[ata] Writing %d sectors to LBA28 0x%x\n", count, lba);
    }
    
    /* Write sectors */
    const uint16_t* data = (const uint16_t*)buffer;
    for (int sec = 0; sec < count; sec++) {
        if (ata_wait_data() != 0) {
            serial_printf("[ata] Write error at sector %d\n", lba + sec);
            return -1;
        }
        
        for (int i = 0; i < 256; i++) {
            outw(ATA_PRIMARY_DATA, data[sec * 256 + i]);
        }
    }
    
    return count;
}

/* Build PRD (Physical Region Descriptor) table for DMA transfer */
static void ata_build_prd(void* buffer, uint32_t count) {
    if (!prd_table || !prd_table_phys) return;
    
    uint64_t phys = (uint64_t)buffer - KERNEL_BASE;  /* Convert to physical */
    uint32_t total_bytes = count * 512;
    uint32_t remaining = total_bytes;
    uint32_t offset = 0;
    int prd_entries = 0;
    
    /* PRD entries are 8 bytes each: 4 bytes phys addr, 2 bytes count, 2 bytes flags */
    uint32_t* prd = (uint32_t*)prd_table;
    
    while (remaining > 0 && prd_entries < 64) {  /* Max 64 PRD entries */
        uint32_t this_chunk = (remaining > 65536) ? 65536 : remaining;
        /* Align to 4K boundary if needed */
        if ((phys + offset) % 4096 + this_chunk > 4096) {
            this_chunk = 4096 - ((phys + offset) % 4096);
        }
        
        prd[prd_entries * 2] = (uint32_t)(phys + offset);
        prd[prd_entries * 2 + 1] = (this_chunk & 0xFFFF) | (prd_entries == 0 ? 0x8000 : 0);  /* EOT on last */
        
        offset += this_chunk;
        remaining -= this_chunk;
        prd_entries++;
    }
    
    /* Mark end of table */
    if (prd_entries < 64) {
        prd[prd_entries * 2] = 0;
        prd[prd_entries * 2 + 1] = 0;
    }
}

/* Initialize Bus Master IDE DMA */
int ata_dma_init(void) {
    serial_puts("[ata] Initializing Bus Master IDE DMA...\n");
    
    /* Find IDE controller on PCI */
    uint8_t bus, device, func;
    if (pci_find_device(0x01, 0x01, &bus, &device, &func) != 0) {
        serial_puts("[ata] No IDE controller found on PCI\n");
        return -1;
    }
    
    serial_printf("[ata] Found IDE controller at %02x:%02x.%d\n", bus, device, func);
    
    /* Enable bus mastering */
    pci_enable_bus_master(bus, device, func);
    
    /* Get BMIDE base address from BAR4 */
    bmide_base = pci_get_bmide_base(bus, device, func);
    if (!bmide_base) {
        serial_puts("[ata] BMIDE base address not found\n");
        return -1;
    }
    
    serial_printf("[ata] BMIDE base = 0x%x\n", bmide_base);
    
    /* Allocate PRD table (1 page, 4K, aligned) */
    uint64_t prd_frame = paging_alloc_frame();
    if (!prd_frame) {
        serial_puts("[ata] Failed to allocate PRD table frame\n");
        return -1;
    }
    prd_table_phys = prd_frame;
    prd_table = (uint8_t*)(prd_frame + KERNEL_BASE);
    memset(prd_table, 0, 4096);
    
    /* Write PRD table address to BMIDE */
    outb(bmide_base + BMIDE_PRD_ADDR_REG, (uint8_t)(prd_table_phys & 0xFF));
    outb(bmide_base + BMIDE_PRD_ADDR_REG + 1, (uint8_t)((prd_table_phys >> 8) & 0xFF));
    outb(bmide_base + BMIDE_PRD_ADDR_REG + 2, (uint8_t)((prd_table_phys >> 16) & 0xFF));
    outb(bmide_base + BMIDE_PRD_ADDR_REG + 3, (uint8_t)((prd_table_phys >> 24) & 0xFF));
    
    /* Check drive 0 DMA capability */
    uint8_t status = inb(bmide_base + BMIDE_STATUS_REG);
    if (!(status & BMIDE_STATUS_DRV0_CAP)) {
        serial_puts("[ata] Drive 0 does not support DMA\n");
        return -1;
    }
    
    /* Enable interrupts for drive 0 (optional) */
    outb(bmide_base + BMIDE_CMD_REG, 0);  /* Clear start/stop */
    
    use_dma = 1;
    serial_puts("[ata] Bus Master IDE DMA initialized successfully\n");
    return 0;
}

/* Wait for DMA completion */
static int ata_wait_dma(void) {
    for (int i = 0; i < 100000; i++) {
        uint8_t status = inb(bmide_base + BMIDE_STATUS_REG);
        if (status & BMIDE_STATUS_INTERRUPT) {
            /* Clear interrupt */
            outb(bmide_base + BMIDE_STATUS_REG, BMIDE_STATUS_INTERRUPT | BMIDE_STATUS_ERROR);
            if (status & BMIDE_STATUS_ERROR) {
                serial_puts("[ata] DMA error\n");
                return -1;
            }
            return 0;
        }
        if (!(status & BMIDE_STATUS_ACTIVE)) {
            /* DMA finished without interrupt */
            return 0;
        }
        __asm__ __volatile__("nop");
    }
    serial_puts("[ata] DMA timeout\n");
    return -1;
}

/* Read sectors using DMA */
int ata_read_dma(uint32_t lba, uint16_t count, void* buffer) {
    if (!use_dma) return -1;
    if (count == 0 || count > 256) return -1;
    
    ata_wait_ready();
    
    /* Build PRD table */
    ata_build_prd(buffer, count);
    
    if (use_lba48 && lba >= (1ULL << 28)) {
        /* LBA48 DMA read */
        outb(ATA_PRIMARY_SECTOR, count & 0xFF);
        outb(ATA_PRIMARY_SECTOR, (count >> 8) & 0xFF);
        outb(ATA_PRIMARY_LBA_LOW, ((uint64_t)lba >> 40) & 0xFF);
        outb(ATA_PRIMARY_CYLINDER, ((uint64_t)lba >> 32) & 0xFF);
        outb(ATA_PRIMARY_CYLINDER + 1, (lba >> 24) & 0xFF);
        outb(ATA_PRIMARY_CYLINDER, (lba >> 16) & 0xFF);
        outb(ATA_PRIMARY_LBA_LOW, (lba >> 8) & 0xFF);
        outb(ATA_PRIMARY_CYLINDER, lba & 0xFF);
        outb(ATA_PRIMARY_HEAD, 0xE0);
        outb(ATA_PRIMARY_STATUS, ATA_CMD_READ_DMA_EXT);
    } else {
        /* LBA28 DMA read */
        outb(ATA_PRIMARY_SECTOR, count);
        outb(ATA_PRIMARY_LBA_LOW, lba & 0xFF);
        outb(ATA_PRIMARY_CYLINDER, (lba >> 8) & 0xFF);
        outb(ATA_PRIMARY_HEAD, 0xE0 | ((lba >> 24) & 0x0F));
        outb(ATA_PRIMARY_STATUS, ATA_CMD_READ_DMA);
    }
    
    /* Start DMA */
    outb(bmide_base + BMIDE_CMD_REG, BMIDE_CMD_START_STOP);  /* Start, read from device */
    
    /* Wait for completion */
    if (ata_wait_dma() != 0) {
        outb(bmide_base + BMIDE_CMD_REG, 0);  /* Stop DMA */
        return -1;
    }
    
    /* Stop DMA */
    outb(bmide_base + BMIDE_CMD_REG, 0);
    
    return count;
}

/* Write sectors using DMA */
int ata_write_dma(uint32_t lba, uint16_t count, const void* buffer) {
    if (!use_dma) return -1;
    if (count == 0 || count > 256) return -1;
    
    ata_wait_ready();
    
    /* Build PRD table */
    ata_build_prd((void*)buffer, count);
    
    if (use_lba48 && lba >= (1ULL << 28)) {
        /* LBA48 DMA write */
        outb(ATA_PRIMARY_SECTOR, count & 0xFF);
        outb(ATA_PRIMARY_SECTOR, (count >> 8) & 0xFF);
        outb(ATA_PRIMARY_LBA_LOW, ((uint64_t)lba >> 40) & 0xFF);
        outb(ATA_PRIMARY_CYLINDER, ((uint64_t)lba >> 32) & 0xFF);
        outb(ATA_PRIMARY_CYLINDER + 1, (lba >> 24) & 0xFF);
        outb(ATA_PRIMARY_CYLINDER, (lba >> 16) & 0xFF);
        outb(ATA_PRIMARY_LBA_LOW, (lba >> 8) & 0xFF);
        outb(ATA_PRIMARY_CYLINDER, lba & 0xFF);
        outb(ATA_PRIMARY_HEAD, 0xE0);
        outb(ATA_PRIMARY_STATUS, ATA_CMD_WRITE_DMA_EXT);
    } else {
        /* LBA28 DMA write */
        outb(ATA_PRIMARY_SECTOR, count);
        outb(ATA_PRIMARY_LBA_LOW, lba & 0xFF);
        outb(ATA_PRIMARY_CYLINDER, (lba >> 8) & 0xFF);
        outb(ATA_PRIMARY_HEAD, 0xE0 | ((lba >> 24) & 0x0F));
        outb(ATA_PRIMARY_STATUS, ATA_CMD_WRITE_DMA);
    }
    
    /* Start DMA */
    outb(bmide_base + BMIDE_CMD_REG, BMIDE_CMD_START_STOP | BMIDE_CMD_READ_WRITE);  /* Start, write to device */
    
    /* Wait for completion */
    if (ata_wait_dma() != 0) {
        outb(bmide_base + BMIDE_CMD_REG, 0);  /* Stop DMA */
        return -1;
    }
    
    /* Stop DMA */
    outb(bmide_base + BMIDE_CMD_REG, 0);
    
    return count;
}

/* Modified read/write to try DMA first, fall back to PIO */
int ata_read_sectors(uint32_t lba, uint16_t count, void* buffer) {
    if (use_dma) {
        int ret = ata_read_dma(lba, count, buffer);
        if (ret > 0) return ret;
        serial_puts("[ata] DMA read failed, falling back to PIO\n");
    }
    /* PIO fallback */
    return ata_read_pio(lba, count, buffer);
}

int ata_write_sectors(uint32_t lba, uint16_t count, const void* buffer) {
    if (use_dma) {
        int ret = ata_write_dma(lba, count, buffer);
        if (ret > 0) return ret;
        serial_puts("[ata] DMA write failed, falling back to PIO\n");
    }
    /* PIO fallback */
    return ata_write_pio(lba, count, buffer);
}

/* PIO read implementation */
int ata_read_pio(uint32_t lba, uint16_t count, void* buffer) {
    if (count == 0 || count > 256) {
        serial_printf("[ata] Invalid sector count: %d\n", count);
        return -1;
    }
    
    ata_wait_ready();
    
    if (use_lba48 && lba >= (1ULL << 28)) {
        /* LBA48 extended read command */
        outb(ATA_PRIMARY_SECTOR, count & 0xFF);
        outb(ATA_PRIMARY_SECTOR, (count >> 8) & 0xFF);
        outb(ATA_PRIMARY_LBA_LOW, ((uint64_t)lba >> 40) & 0xFF);
        outb(ATA_PRIMARY_CYLINDER, ((uint64_t)lba >> 32) & 0xFF);
        outb(ATA_PRIMARY_CYLINDER + 1, (lba >> 24) & 0xFF);
        outb(ATA_PRIMARY_CYLINDER, (lba >> 16) & 0xFF);
        outb(ATA_PRIMARY_LBA_LOW, (lba >> 8) & 0xFF);
        outb(ATA_PRIMARY_CYLINDER, lba & 0xFF);
        outb(ATA_PRIMARY_HEAD, 0xE0);
        outb(ATA_PRIMARY_STATUS, ATA_CMD_READ_SECTORS_EXT);
        serial_printf("[ata] Reading %d sectors from LBA48 0x%llx\n", count, (uint64_t)lba);
    } else {
        /* LBA28 read command */
        outb(ATA_PRIMARY_SECTOR, count);
        outb(ATA_PRIMARY_LBA_LOW, lba & 0xFF);
        outb(ATA_PRIMARY_CYLINDER, (lba >> 8) & 0xFF);
        outb(ATA_PRIMARY_HEAD, 0xE0 | ((lba >> 24) & 0x0F));
        outb(ATA_PRIMARY_STATUS, ATA_CMD_READ_SECTORS);
        serial_printf("[ata] Reading %d sectors from LBA28 0x%x\n", count, lba);
    }
    
    uint16_t* data = (uint16_t*)buffer;
    for (int sec = 0; sec < count; sec++) {
        if (ata_wait_data() != 0) {
            serial_printf("[ata] Read error at sector %d\n", lba + sec);
            return -1;
        }
        for (int i = 0; i < 256; i++) {
            data[sec * 256 + i] = inw(ATA_PRIMARY_DATA);
        }
    }
    return count;
}

/* PIO write implementation */
int ata_write_pio(uint32_t lba, uint16_t count, const void* buffer) {
    if (count == 0 || count > 256) {
        serial_printf("[ata] Invalid sector count: %d\n", count);
        return -1;
    }
    
    ata_wait_ready();
    
    if (use_lba48 && lba >= (1ULL << 28)) {
        outb(ATA_PRIMARY_SECTOR, count & 0xFF);
        outb(ATA_PRIMARY_SECTOR, (count >> 8) & 0xFF);
        outb(ATA_PRIMARY_LBA_LOW, ((uint64_t)lba >> 40) & 0xFF);
        outb(ATA_PRIMARY_CYLINDER, ((uint64_t)lba >> 32) & 0xFF);
        outb(ATA_PRIMARY_CYLINDER + 1, (lba >> 24) & 0xFF);
        outb(ATA_PRIMARY_CYLINDER, (lba >> 16) & 0xFF);
        outb(ATA_PRIMARY_LBA_LOW, (lba >> 8) & 0xFF);
        outb(ATA_PRIMARY_CYLINDER, lba & 0xFF);
        outb(ATA_PRIMARY_HEAD, 0xE0);
        outb(ATA_PRIMARY_STATUS, ATA_CMD_WRITE_SECTORS_EXT);
        serial_printf("[ata] Writing %d sectors to LBA48 0x%llx\n", count, (uint64_t)lba);
    } else {
        outb(ATA_PRIMARY_SECTOR, count);
        outb(ATA_PRIMARY_LBA_LOW, lba & 0xFF);
        outb(ATA_PRIMARY_CYLINDER, (lba >> 8) & 0xFF);
        outb(ATA_PRIMARY_HEAD, 0xE0 | ((lba >> 24) & 0x0F));
        outb(ATA_PRIMARY_STATUS, ATA_CMD_WRITE_SECTORS);
        serial_printf("[ata] Writing %d sectors to LBA28 0x%x\n", count, lba);
    }
    
    const uint16_t* data = (const uint16_t*)buffer;
    for (int sec = 0; sec < count; sec++) {
        if (ata_wait_data() != 0) {
            serial_printf("[ata] Write error at sector %d\n", lba + sec);
            return -1;
        }
        for (int i = 0; i < 256; i++) {
            outw(ATA_PRIMARY_DATA, data[sec * 256 + i]);
        }
    }
    return count;
}

uint64_t ata_get_sector_count(void) {
    return disk_sector_count;
}

/* Block ops wrappers */
static int ata_ops_read(uint32_t lba, uint16_t count, void* buffer) {
    return ata_read_sectors(lba, count, buffer);
}
static int ata_ops_write(uint32_t lba, uint16_t count, const void* buffer) {
    return ata_write_sectors(lba, count, buffer);
}
static uint64_t ata_ops_size(void) {
    return ata_get_sector_count();
}
static int ata_ops_sync(void) { return 0; }

int ata_register_block_device(const char* name) {
    static block_ops_t ops = {
        .read = ata_ops_read,
        .write = ata_ops_write,
        .get_size = ata_ops_size,
        .sync = ata_ops_sync
    };
    return block_register(name, &ops, 512);
}
