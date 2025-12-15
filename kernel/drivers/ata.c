#include "ata.h"
#include "../serial.h"
#include "../panic.h"
#include "../block.h"

static uint64_t disk_sector_count = 0;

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
    
    /* Sector count at words 100-103 (LBA48) */
    disk_sector_count = ((uint64_t)buffer[103] << 48) |
                        ((uint64_t)buffer[102] << 32) |
                        ((uint64_t)buffer[101] << 16) |
                        ((uint64_t)buffer[100] << 0);
    
    /* Fallback to LBA28 if LBA48 not valid */
    if (disk_sector_count == 0) {
        disk_sector_count = ((uint32_t)buffer[61] << 16) | buffer[60];
    }
    
    serial_printf("[ata] Disk: %d sectors (%.1f MB)\n", 
                 disk_sector_count, 
                 disk_sector_count / 2048.0f);
}

int ata_read_sectors(uint32_t lba, uint16_t count, void* buffer) {
    if (count == 0 || count > 256) {
        serial_printf("[ata] Invalid sector count: %d\n", count);
        return -1;
    }
    
    ata_wait_ready();
    
    /* Set LBA and sector count (LBA28 mode) */
    outb(ATA_PRIMARY_SECTOR, count);
    outb(ATA_PRIMARY_CYLINDER, lba & 0xFF);
    outb(ATA_PRIMARY_CYLINDER + 1, (lba >> 8) & 0xFF);
    outb(ATA_PRIMARY_HEAD, 0xE0 | ((lba >> 24) & 0x0F));  /* LBA mode, drive 0 */
    
    /* Issue read command */
    outb(ATA_PRIMARY_STATUS, ATA_CMD_READ_SECTORS);
    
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
    
    serial_printf("[ata] Read %d sectors from LBA %d\n", count, lba);
    return count;
}

int ata_write_sectors(uint32_t lba, uint16_t count, const void* buffer) {
    if (count == 0 || count > 256) {
        serial_printf("[ata] Invalid sector count: %d\n", count);
        return -1;
    }
    
    ata_wait_ready();
    
    /* Set LBA and sector count */
    outb(ATA_PRIMARY_SECTOR, count);
    outb(ATA_PRIMARY_CYLINDER, lba & 0xFF);
    outb(ATA_PRIMARY_CYLINDER + 1, (lba >> 8) & 0xFF);
    outb(ATA_PRIMARY_HEAD, 0xE0 | ((lba >> 24) & 0x0F));
    
    /* Issue write command */
    outb(ATA_PRIMARY_STATUS, ATA_CMD_WRITE_SECTORS);
    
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
    
    serial_printf("[ata] Wrote %d sectors at LBA %d\n", count, lba);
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
