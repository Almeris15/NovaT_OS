#ifndef _DEVFS_H
#define _DEVFS_H

#include <stdint.h>

/* Device filesystem - virtual /dev/ mount */

#define DEVFS_PATH_PREFIX "/dev/"
#define DEVFS_MAX_DEVS    32
#define DEVFS_MAX_TTYS    8

typedef enum {
    DEV_CHAR,      /* Character device */
    DEV_BLOCK,     /* Block device */
    DEV_NULL,      /* /dev/null - discard all writes, return EOF on reads */
    DEV_ZERO,      /* /dev/zero - return infinite zeros on read, discard on write */
    DEV_RANDOM,    /* /dev/random - return entropy-based random bytes (blocking) */
    DEV_URANDOM,   /* /dev/urandom - return non-blocking PRNG bytes */
    DEV_TTY,       /* /dev/ttyN - terminal device */
    DEV_FB,        /* /dev/fb - framebuffer device */
    DEV_FAULT_READ,  /* /dev/fail-read - test-only injected read failure */
    DEV_FAULT_WRITE, /* /dev/fail-write - test-only injected write failure */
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

/* Entropy collection for random device */
void devfs_add_entropy(uint32_t entropy);
int devfs_get_entropy_estimate(void);

/* Collect keyboard entropy from scancodes */
void devfs_collect_keyboard_entropy(uint8_t scancode);

/* Collect timer entropy */
void devfs_collect_timer_entropy(void);

/* Virtual terminal management */
int devfs_tty_switch(int tty_num);
int devfs_tty_get_active(void);

/* Framebuffer device */
int devfs_fb_write(const void* buffer, uint32_t size, uint32_t width, uint32_t height, uint32_t pitch, uint32_t bpp);

/* Register devfs under VFS and mount at /dev */
int devfs_register_vfs(void);

#endif
