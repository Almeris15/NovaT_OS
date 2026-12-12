#include <fs/devfs.h>
#include <fs/vfs.h>
#include <drivers/serial.h>
#include <mm/heap.h>
#include <string.h>
#include <drivers/console.h>
#include <drivers/timer.h>
#include <drivers/keyboard.h>
#include <drivers/framebuffer.h>

#ifndef U2_TEST
#define U2_TEST 0
#endif

static devfs_entry_t devfs_devices[DEVFS_MAX_DEVS];

/* ============================================================
 * VFS operations for devfs (formal registration under VFS)
 * Actual device I/O is handled by vfs.c's hardcoded /dev/ path
 * detection; these ops provide the mount hook and stubs.
 * ============================================================ */

static int devfs_vfs_mount(const char* device) {
    (void)device;
    serial_puts("[vfs] mounted /dev (devfs)\n");
    return 0;
}

static int devfs_vfs_unmount(void) {
    return -1;
}

static int devfs_vfs_open(const char* path) {
    (void)path;
    /* Device lookup is handled by vfs_open via devfs_is_device */
    return 0;
}

static int devfs_vfs_read(int fd, void* buffer, uint32_t size) {
    (void)fd;
    (void)buffer;
    (void)size;
    return -1;
}

static int devfs_vfs_write(int fd, const void* buffer, uint32_t size) {
    (void)fd;
    (void)buffer;
    (void)size;
    return -1;
}

static int devfs_vfs_stat(const char* path, vfs_stat_t* stat) {
    (void)path;
    (void)stat;
    return -1;
}

static int devfs_vfs_readdir(const char* path) {
    (void)path;
    return -1;
}

static int devfs_vfs_mkdir(const char* path, uint32_t mode) {
    (void)path;
    (void)mode;
    return -1;
}

static int devfs_vfs_rmdir(const char* path) {
    (void)path;
    return -1;
}

static int devfs_vfs_unlink(const char* path) {
    (void)path;
    return -1;
}

static int devfs_vfs_close(int fd) {
    (void)fd;
    return -1;
}

static vfs_ops_t devfs_ops = {
    .mount = devfs_vfs_mount,
    .unmount = devfs_vfs_unmount,
    .open = devfs_vfs_open,
    .close = devfs_vfs_close,
    .read = devfs_vfs_read,
    .write = devfs_vfs_write,
    .stat = devfs_vfs_stat,
    .readdir = devfs_vfs_readdir,
    .mkdir = devfs_vfs_mkdir,
    .rmdir = devfs_vfs_rmdir,
    .unlink = devfs_vfs_unlink,
};

/* ============================================================
 * Entropy Pool for /dev/random
 * ============================================================
 */
#define ENTROPY_POOL_SIZE 256
static uint8_t entropy_pool[ENTROPY_POOL_SIZE];
static int entropy_pool_pos = 0;
static int entropy_estimate = 0;  /* Estimated bits of entropy */

/* Simple LFSR-based pseudo-random number generator (for /dev/urandom) */
static uint32_t urandom_seed = 0x12345678;

static uint32_t next_urandom(void) {
    urandom_seed = (urandom_seed >> 1) ^ (-(urandom_seed & 1) & 0xB400DF);
    return urandom_seed;
}

/* Add entropy to the pool (called from interrupt handlers, etc.) */
void devfs_add_entropy(uint32_t entropy) {
    /* Mix entropy into pool */
    uint8_t* bytes = (uint8_t*)&entropy;
    for (int i = 0; i < 4; i++) {
        entropy_pool[entropy_pool_pos] ^= bytes[i];
        entropy_pool_pos = (entropy_pool_pos + 1) % ENTROPY_POOL_SIZE;
    }
    /* Conservatively estimate 1 bit of entropy per interrupt */
    entropy_estimate = entropy_estimate < 256 ? entropy_estimate + 1 : 256;
}

int devfs_get_entropy_estimate(void) {
    return entropy_estimate;
}

/* Extract random bytes from entropy pool */
static int extract_entropy(uint8_t* out, uint32_t size) {
    if (entropy_estimate < 8) {
        /* Not enough entropy - would block in real implementation */
        return -1;
    }
    
    for (uint32_t i = 0; i < size; i++) {
        /* Simple hash of pool position for output */
        uint32_t idx = (entropy_pool_pos + i * 7) % ENTROPY_POOL_SIZE;
        out[i] = entropy_pool[idx] ^ (uint8_t)(next_urandom() & 0xFF);
    }
    
    /* Consume entropy estimate */
    entropy_estimate -= (size * 8);
    if (entropy_estimate < 0) entropy_estimate = 0;
    
    return (int)size;
}

/* ============================================================
 * Virtual Terminal Management
 * ============================================================
 */
static int active_tty = 0;
static devfs_entry_t* tty_devices[DEVFS_MAX_TTYS];

int devfs_tty_switch(int tty_num) {
    if (tty_num < 0 || tty_num >= DEVFS_MAX_TTYS) return -1;
    if (!tty_devices[tty_num]) return -1;
    active_tty = tty_num;
    serial_printf("[devfs] Switched to tty%d\n", tty_num);
    return 0;
}

int devfs_tty_get_active(void) {
    return active_tty;
}

/* ============================================================
 * Device Filesystem Core
 * ============================================================
 */
void devfs_init(void) {
    memset(devfs_devices, 0, sizeof(devfs_devices));
    memset(tty_devices, 0, sizeof(tty_devices));
    entropy_pool_pos = 0;
    entropy_estimate = 0;
    active_tty = 0;
    serial_puts("[devfs] Initializing device filesystem\n");
    
    /* Register standard devices */
    devfs_register("null", DEV_NULL, 0);
    devfs_register("zero", DEV_ZERO, 0);
    devfs_register("random", DEV_RANDOM, 0);
    devfs_register("urandom", DEV_URANDOM, 0);
    devfs_register("tty0", DEV_TTY, 0);
    devfs_register("tty1", DEV_TTY, 1);
    devfs_register("tty2", DEV_TTY, 2);
    devfs_register("tty3", DEV_TTY, 3);
    devfs_register("fb", DEV_FB, 0);

#if U2_TEST
    /* U2/G16 fault injection: faithful device I/O errors for the userland file
     * utilities. The nodes only exist in the vm-userland test profile. */
    devfs_register("fail-read", DEV_FAULT_READ, 0);
    devfs_register("fail-write", DEV_FAULT_WRITE, 0);
#endif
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
            
            if (type == DEV_TTY) {
                tty_devices[minor] = &devfs_devices[i];
            }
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
            /* Return zeros - optimized with zero page mapping in kernel */
            memset(buf, 0, size);
            return (int)size;
        
        case DEV_RANDOM:
            /* Return entropy-based random bytes (blocks if not enough entropy) */
            if (extract_entropy(buf, size) < 0) {
                /* Not enough entropy - block until available (simplified: return partial) */
                return 0;
            }
            return (int)size;
        
        case DEV_URANDOM:
            /* Return non-blocking PRNG bytes */
            for (uint32_t i = 0; i < size; i++) {
                buf[i] = (uint8_t)(next_urandom() & 0xFF);
            }
            return (int)size;
        
        case DEV_TTY:
            /* Read from console (stdin) - only from active TTY */
            if (dev->minor != active_tty) {
                return 0; /* Not active TTY, return EOF */
            }
            for (uint32_t i = 0; i < size; i++) {
                extern char keyboard_getchar(void);
                buf[i] = keyboard_getchar();
                if (buf[i] == '\r' || buf[i] == '\n') {
                    buf[i] = '\n';
                    return (int)(i + 1);
                }
            }
            return (int)size;
        
        case DEV_FB:
            /* Framebuffer read not implemented */
            return -1;

        case DEV_FAULT_READ:
            serial_printf("[devfs] injected read fault: %s\n", path);
            return -1;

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
            /* Use writes as entropy input */
            for (uint32_t i = 0; i < size; i += 4) {
                uint32_t val = 0;
                if (i + 3 < size) {
                    val = buf[i] | (buf[i+1] << 8) | (buf[i+2] << 16) | (buf[i+3] << 24);
                } else {
                    for (uint32_t j = i; j < size && j < i + 4; j++) {
                        val |= (buf[j] << ((j - i) * 8));
                    }
                }
                devfs_add_entropy(val);
            }
            return (int)size;
        
        case DEV_URANDOM:
            /* Discard writes (or use as entropy) */
            return (int)size;
        
        case DEV_TTY:
            /* Write to console (stdout) - only to active TTY */
            if (dev->minor != active_tty) {
                return 0; /* Not active TTY */
            }
            for (uint32_t i = 0; i < size; i++) {
                console_putchar(buf[i]);
            }
            return (int)size;
        
        case DEV_FB:
            /* Framebuffer write - requires width/height/pitch/bpp */
            return devfs_fb_write(buf, size, 0, 0, 0, 0);

        case DEV_FAULT_WRITE:
            serial_printf("[devfs] injected write fault: %s\n", path);
            return -1;

        default:
            return -1;
    }
}

int devfs_is_device(const char* path) {
    if (!path) return 0;
    if (strncmp(path, DEVFS_PATH_PREFIX, 5) != 0) return 0;
    return devfs_find(path) != NULL;
}

/* Framebuffer device write */
int devfs_fb_write(const void* buffer, uint32_t size, uint32_t width, uint32_t height, uint32_t pitch, uint32_t bpp) {
    /* Use framebuffer driver if available */
    extern int framebuffer_write(const void* buf, uint32_t sz, uint32_t w, uint32_t h, uint32_t p, uint32_t bpp);
    return framebuffer_write(buffer, size, width, height, pitch, bpp);
}

/* Collect entropy from timer (call periodically) */
void devfs_collect_timer_entropy(void) {
    uint64_t ticks = timer_get_ticks();
    devfs_add_entropy((uint32_t)(ticks & 0xFFFFFFFF) ^ (uint32_t)(ticks >> 32));
}

/* Collect entropy from keyboard (call on keypress) */
void devfs_collect_keyboard_entropy(uint8_t scancode) {
    devfs_add_entropy((uint32_t)scancode << 24 | (uint32_t)timer_get_ticks());
}

/* Collect entropy from mouse (call on mouse event) */
void devfs_collect_mouse_entropy(int dx, int dy, uint8_t buttons) {
    devfs_add_entropy(((uint32_t)dx << 16) | ((uint32_t)dy << 8) | buttons);
}

/* Register devfs under VFS and mount at /dev */
int devfs_register_vfs(void) {
    vfs_register("devfs", &devfs_ops);
    return vfs_mount("/dev", "devfs", "");
}
