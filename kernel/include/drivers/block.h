#ifndef _BLOCK_H
#define _BLOCK_H

#include <stdint.h>

/* Block device interface */

/* Block device operations. Each callback receives the device context that
 * was supplied to block_register(), so one driver can expose several drives
 * or controller ports without global state. */
typedef struct {
    int (*read)(void* ctx, uint32_t lba, uint16_t count, void* buffer);
    int (*write)(void* ctx, uint32_t lba, uint16_t count, const void* buffer);
    uint64_t (*get_size)(void* ctx);
    int (*sync)(void* ctx);
} block_ops_t;

#define BLOCK_NAME_MAX 16

/* Block device structure */
typedef struct {
    char name[BLOCK_NAME_MAX];
    block_ops_t* ops;
    void* ctx;
    uint64_t sector_count;
    uint32_t sector_size;
} block_device_t;

/* Initialize block device layer */
void block_init(void);

/* Register block device */
int block_register(const char* name, block_ops_t* ops, void* ctx, uint32_t sector_size);

/* Remove a block device. The caller must invalidate any cache entries first. */
int block_unregister(const char* name);

/* Enumerate registered devices */
int block_get_count(void);
const char* block_get_name(int index);
uint32_t block_get_sector_size(const char* device);

/* Read blocks */
int block_read(const char* device, uint32_t lba, uint16_t count, void* buffer);

/* Write blocks */
int block_write(const char* device, uint32_t lba, uint16_t count, const void* buffer);

/* Get device size */
uint64_t block_get_size(const char* device);

/* Sync device */
int block_sync(const char* device);

#endif
