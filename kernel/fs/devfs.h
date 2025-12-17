#ifndef _DEVFS_H
#define _DEVFS_H

#include <stdint.h>

/* Device filesystem - virtual /dev/ mount */

#define DEVFS_PATH_PREFIX "/dev/"
#define DEVFS_MAX_DEVS    32

typedef enum {
    DEV_CHAR,      /* Character device */
    DEV_BLOCK,     /* Block device */
    DEV_NULL,      /* /dev/null - discard all writes, return EOF on reads */
    DEV_ZERO,      /* /dev/zero - return infinite zeros on read, discard on write */
    DEV_RANDOM,    /* /dev/random - return pseudo-random bytes */
    DEV_TTY,       /* /dev/ttyN - terminal device */
} devfs_type_t;

typedef struct {
    int in_use;
    char path[64];
    devfs_type_t type;
    int minor;     /* For ttyN, this is the terminal number */
    uint32_t mode;
} devfs_entry_t;

/* Initialize device filesystem */
void devfs_init(void);

/* Register a device */
int devfs_register(const char* name, devfs_type_t type, int minor);

/* Read from device */
int devfs_read(const char* path, void* buffer, uint32_t size);

/* Write to device */
int devfs_write(const char* path, const void* buffer, uint32_t size);

/* Check if path is a device */
int devfs_is_device(const char* path);

#endif
