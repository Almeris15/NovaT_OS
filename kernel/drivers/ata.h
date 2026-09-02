#ifndef _ATA_H
#define _ATA_H

#include <stdint.h>

/* ATA I/O ports */
#define ATA_PRIMARY_DATA     0x1F0
#define ATA_PRIMARY_ERROR    0x1F1
#define ATA_PRIMARY_SECTOR   0x1F2
#define ATA_PRIMARY_LBA_LOW  0x1F3
#define ATA_PRIMARY_CYLINDER 0x1F4
#define ATA_PRIMARY_HEAD     0x1F6
#define ATA_PRIMARY_STATUS   0x1F7
#define ATA_PRIMARY_CONTROL  0x3F6

/* ATA Commands */
#define ATA_CMD_READ_SECTORS    0x20   /* LBA28 Read */
#define ATA_CMD_WRITE_SECTORS   0x30   /* LBA28 Write */
#define ATA_CMD_READ_SECTORS_EXT  0x24 /* LBA48 Read */
#define ATA_CMD_WRITE_SECTORS_EXT 0x34 /* LBA48 Write */
#define ATA_CMD_IDENTIFY        0xEC

/* Status bits */
#define ATA_STATUS_BSY   0x80
#define ATA_STATUS_RDY   0x40
#define ATA_STATUS_DF    0x20
#define ATA_STATUS_DSC   0x10
#define ATA_STATUS_DRQ   0x08
#define ATA_STATUS_CORR  0x04
#define ATA_STATUS_IDX   0x02
#define ATA_STATUS_ERR   0x01

/* Initialize ATA controller */
void ata_init(void);

/* Read sectors from disk */
int ata_read_sectors(uint32_t lba, uint16_t count, void* buffer);

/* Write sectors to disk */
int ata_write_sectors(uint32_t lba, uint16_t count, const void* buffer);

/* Get disk size in sectors */
uint64_t ata_get_sector_count(void);

/* Register ATA drive 0 as a block device with the given name */
int ata_register_block_device(const char* name);

#endif
