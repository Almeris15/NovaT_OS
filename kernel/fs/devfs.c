#include "devfs.h"
#include "../serial.h"
#include "../heap.h"
#include "../string.h"
#include "../console.h"

static devfs_entry_t devfs_devices[DEVFS_MAX_DEVS];

/* Simple LFSR-based pseudo-random number generator */
static uint32_t random_seed = 0x12345678;

static uint32_t next_random(void) {
    random_seed = (random_seed >> 1) ^ (-(random_seed & 1) & 0xB400DF);
    return random_seed;
}

void devfs_init(void) {
    memset(devfs_devices, 0, sizeof(devfs_devices));
    serial_puts("[devfs] Initializing device filesystem\n");
    
    /* Register standard devices */
    devfs_register("null", DEV_NULL, 0);
    devfs_register("zero", DEV_ZERO, 0);
    devfs_register("random", DEV_RANDOM, 0);
    devfs_register("tty0", DEV_TTY, 0);
    devfs_register("tty1", DEV_TTY, 1);
}

int devfs_register(const char* name, devfs_type_t type, int minor) {
    if (!name) return -1;
    
    for (int i = 0; i < DEVFS_MAX_DEVS; i++) {
        if (!devfs_devices[i].in_use) {
            devfs_devices[i].in_use = 1;
            snprintf(devfs_devices[i].path, sizeof(devfs_devices[i].path), "/dev/%s", name);
            devfs_devices[i].type = type;
            devfs_devices[i].minor = minor;
            devfs_devices[i].mode = 0666; /* Character device rw-rw-rw- */
            serial_printf("[devfs] Registered: %s\n", devfs_devices[i].path);
            return 0;
        }
    }
    return -1;
}

static devfs_entry_t* devfs_find(const char* path) {
    for (int i = 0; i < DEVFS_MAX_DEVS; i++) {
        if (devfs_devices[i].in_use && strcmp(devfs_devices[i].path, path) == 0) {
            return &devfs_devices[i];
        }
    }
    return NULL;
}

int devfs_read(const char* path, void* buffer, uint32_t size) {
    if (!path || !buffer || size == 0) return -1;
    
    devfs_entry_t* dev = devfs_find(path);
    if (!dev) return -1;
    
    uint8_t* buf = (uint8_t*)buffer;
    
    switch (dev->type) {
        case DEV_NULL:
            /* EOF on read */
            return 0;
        
        case DEV_ZERO:
            /* Return zeros */
            memset(buf, 0, size);
            return (int)size;
        
        case DEV_RANDOM:
            /* Return pseudo-random bytes */
            for (uint32_t i = 0; i < size; i++) {
                buf[i] = (uint8_t)(next_random() & 0xFF);
            }
            return (int)size;
        
        case DEV_TTY:
            /* Read from console (stdin) */
            for (uint32_t i = 0; i < size; i++) {
                extern char keyboard_getchar(void);
                buf[i] = keyboard_getchar();
                if (buf[i] == '\r') {
                    buf[i] = '\n';
                    return (int)(i + 1);
                }
            }
            return (int)size;
        
        default:
            return -1;
    }
}

int devfs_write(const char* path, const void* buffer, uint32_t size) {
    if (!path || !buffer) return 0; /* Silently discard on null args */
    
    devfs_entry_t* dev = devfs_find(path);
    if (!dev) return -1;
    
    const uint8_t* buf = (const uint8_t*)buffer;
    
    switch (dev->type) {
        case DEV_NULL:
            /* Discard all writes */
            return (int)size;
        
        case DEV_ZERO:
            /* Discard all writes */
            return (int)size;
        
        case DEV_RANDOM:
            /* Discard writes */
            return (int)size;
        
        case DEV_TTY:
            /* Write to console (stdout) */
            for (uint32_t i = 0; i < size; i++) {
                console_putchar(buf[i]);
            }
            return (int)size;
        
        default:
            return -1;
    }
}

int devfs_is_device(const char* path) {
    if (!path) return 0;
    if (strncmp(path, DEVFS_PATH_PREFIX, 5) != 0) return 0;
    return devfs_find(path) != NULL;
}
