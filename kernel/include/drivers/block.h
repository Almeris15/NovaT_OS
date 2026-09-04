#ifndef _BLOCK_H
#define _BLOCK_H

#include <stdint.h>

/* Block device interface */

/* Block device operations */
typedef struct {
    int (*read)(uint32_t lba, uint16_t count, void* buffer);
    int (*write)(uint32_t lba, uint16_t count, const void* buffer);
    uint64_t (*get_size)(void);
    int (*sync)(void);
} block_ops_t;

/* Block device structure */
typedef struct {
    const char* name;
    block_ops_t* ops;
    uint64_t sector_count;
    uint32_t sector_size;
} block_device_t;

/* Initialize block device layer */
void block_init(void);

/* Register block device */
int block_register(const char* name, block_ops_t* ops, uint32_t sector_size);

/* Read blocks */
int block_read(const char* device, uint32_t lba, uint16_t count, void* buffer);

/* Write blocks */
int block_write(const char* device, uint32_t lba, uint16_t count, const void* buffer);

/* Get device size */
uint64_t block_get_size(const char* device);

/* Sync device */
int block_sync(const char* device);

#endif
