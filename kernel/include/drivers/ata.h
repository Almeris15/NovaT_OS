#ifndef _ATA_H
#define _ATA_H

#include <stdint.h>

/* ATA I/O port offsets (relative to a channel's command block) */
#define ATA_REG_DATA        0
#define ATA_REG_ERROR       1
#define ATA_REG_FEATURES    1
#define ATA_REG_COUNT       2
#define ATA_REG_LBA_LOW     3
#define ATA_REG_LBA_MID     4
#define ATA_REG_LBA_HIGH    5
#define ATA_REG_DEVICE      6
#define ATA_REG_STATUS      7
#define ATA_REG_COMMAND     7

/* Legacy port numbers kept for readability in logs/tests. */
#define ATA_PRIMARY_DATA     0x1F0
#define ATA_PRIMARY_ERROR    0x1F1
#define ATA_PRIMARY_SECTOR   0x1F2
#define ATA_PRIMARY_LBA_LOW  0x1F3
#define ATA_PRIMARY_CYLINDER 0x1F4
#define ATA_PRIMARY_HEAD     0x1F6
#define ATA_PRIMARY_STATUS   0x1F7
#define ATA_PRIMARY_CONTROL  0x3F6
#define ATA_SECONDARY_DATA   0x170
#define ATA_SECONDARY_CONTROL 0x376

/* ATA Commands */
#define ATA_CMD_READ_SECTORS      0x20   /* LBA28 Read */
#define ATA_CMD_WRITE_SECTORS     0x30   /* LBA28 Write */
#define ATA_CMD_READ_SECTORS_EXT  0x24   /* LBA48 Read */
#define ATA_CMD_WRITE_SECTORS_EXT 0x34   /* LBA48 Write */
#define ATA_CMD_IDENTIFY          0xEC
#define ATA_CMD_READ_DMA_EXT      0x25   /* LBA48 Read DMA */
#define ATA_CMD_WRITE_DMA_EXT     0x35   /* LBA48 Write DMA */
#define ATA_CMD_READ_DMA          0xC8   /* LBA28 Read DMA */
#define ATA_CMD_WRITE_DMA         0xCA   /* LBA28 Write DMA */
#define ATA_CMD_FLUSH_CACHE       0xE7
#define ATA_CMD_FLUSH_CACHE_EXT   0xEA

/* Status bits */
#define ATA_STATUS_BSY   0x80
#define ATA_STATUS_RDY   0x40
#define ATA_STATUS_DF    0x20
#define ATA_STATUS_DSC   0x10
#define ATA_STATUS_DRQ   0x08
#define ATA_STATUS_CORR  0x04
#define ATA_STATUS_IDX   0x02
#define ATA_STATUS_ERR   0x01

/* Bus Master IDE registers (relative to BMIDE base) */
#define BMIDE_CMD_REG       0x00  /* Command register */
#define BMIDE_STATUS_REG    0x02  /* Status register */
#define BMIDE_PRD_ADDR_REG  0x04  /* PRD table address */

#define BMIDE_CMD_START_STOP    0x01
#define BMIDE_CMD_READ_WRITE    0x08  /* 0=read, 1=write */
#define BMIDE_STATUS_ACTIVE     0x01
#define BMIDE_STATUS_ERROR      0x02
#define BMIDE_STATUS_INTERRUPT  0x04
#define BMIDE_STATUS_DRV0_CAP   0x20
#define BMIDE_STATUS_DRV1_CAP   0x40
#define BMIDE_STATUS_SIMPLEX    0x80

/* Transfer selection. AUTO uses DMA when available and falls back to PIO. */
typedef enum {
    ATA_MODE_AUTO = 0,
    ATA_MODE_PIO = 1,
    ATA_MODE_DMA = 2
} ata_mode_t;

/* Probe all ATA channels and drives. Returns the number of drives found. */
int ata_init(void);

/* Select the transfer mode used by block I/O. Raw PIO/DMA helpers bypass it. */
void ata_set_mode(ata_mode_t mode);
ata_mode_t ata_get_mode(void);

/* Enumerated drives */
int ata_get_drive_count(void);
const char* ata_get_drive_name(int index);
uint64_t ata_get_drive_sectors(int index);

/* Read/write using the selected mode (splits into <=256-sector commands). */
int ata_read_sectors(int index, uint32_t lba, uint16_t count, void* buffer);
int ata_write_sectors(int index, uint32_t lba, uint16_t count, const void* buffer);

/* Explicit transport helpers used by the storage self-test. */
int ata_read_pio(int index, uint32_t lba, uint16_t count, void* buffer);
int ata_write_pio(int index, uint32_t lba, uint16_t count, const void* buffer);
int ata_read_dma(int index, uint32_t lba, uint16_t count, void* buffer);
int ata_write_dma(int index, uint32_t lba, uint16_t count, const void* buffer);
int ata_flush(int index);

/* Register every probed drive as a block device (ata0, ata1, ...). */
int ata_register_block_devices(void);

/* Legacy helpers */
uint64_t ata_get_sector_count(int index);
int ata_dma_init(void);

#endif
