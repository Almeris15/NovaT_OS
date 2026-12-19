#include <drivers/block.h>
#include <drivers/serial.h>
#include <lib/string.h>
#include <task/io_lock.h>

#define BLOCK_MAX_DEVICES 8

static block_device_t devices[BLOCK_MAX_DEVICES];
static int device_count = 0;

void block_init(void) {
    serial_puts("[block] Initializing block device layer\n");
    memset(devices, 0, sizeof(devices));
    device_count = 0;
}

int block_register(const char* name, block_ops_t* ops, void* ctx, uint32_t sector_size) {
    if (!name || !ops || sector_size == 0) return -1;

    io_lock();

    /* Re-registering a name would create a second entry that no lookup can
     * reach; reject it instead of silently shadowing the first device. */
    for (int i = 0; i < device_count; i++) {
        if (strcmp(devices[i].name, name) == 0) {
            serial_printf("[block] Duplicate block device name: %s\n", name);
            io_unlock();
            return -1;
        }
    }

    if (device_count >= BLOCK_MAX_DEVICES) {
        serial_puts("[block] Too many block devices\n");
        io_unlock();
        return -1;
    }

    block_device_t* dev = &devices[device_count];
    memset(dev, 0, sizeof(*dev));
    strncpy(dev->name, name, BLOCK_NAME_MAX - 1);
    dev->name[BLOCK_NAME_MAX - 1] = '\0';
    dev->ops = ops;
    dev->ctx = ctx;
    dev->sector_size = sector_size;

    if (ops->get_size) {
        dev->sector_count = ops->get_size(ctx);
    }

    device_count++;

    serial_puts("[block] Registered block device: ");
    serial_puts(dev->name);
    serial_puts(" sectors=");
    {
        char buf[24];
        int idx = 0;
        uint64_t sc = dev->sector_count;
        if (sc == 0) buf[idx++] = '0';
        while (sc > 0) { buf[idx++] = '0' + (sc % 10); sc /= 10; }
        for (int i = idx - 1; i >= 0; i--) serial_putc(buf[i]);
    }
    serial_puts("\n");
    io_unlock();

    return 0;
}

int block_get_count(void) {
    return device_count;
}

const char* block_get_name(int index) {
    if (index < 0 || index >= device_count) return NULL;
    return devices[index].name;
}

int block_unregister(const char* name) {
    if (!name) return -1;
    io_lock();

    for (int i = 0; i < device_count; i++) {
        if (strcmp(devices[i].name, name) != 0) continue;

        for (int j = i; j < device_count - 1; j++) {
            devices[j] = devices[j + 1];
        }
        device_count--;
        memset(&devices[device_count], 0, sizeof(devices[device_count]));
        io_unlock();
        return 0;
    }
    io_unlock();
    return -1;
}

uint32_t block_get_sector_size(const char* device) {
    for (int i = 0; i < device_count; i++) {
        if (strcmp(devices[i].name, device) == 0) {
            return devices[i].sector_size;
        }
    }
    return 0;
}

static block_device_t* block_get_device(const char* name) {
    if (!name) return NULL;
    for (int i = 0; i < device_count; i++) {
        if (strcmp(devices[i].name, name) == 0) {
            return &devices[i];
        }
    }
    return NULL;
}

static int block_range_ok(const block_device_t* dev, uint32_t lba, uint16_t count) {
    if (count == 0) return 0;
    if (dev->sector_count == 0) return 1;
    /* The transfer API uses 32-bit LBAs; reject ranges that would wrap. */
    if ((uint64_t)lba + count > 0xFFFFFFFFULL) return 0;
    return ((uint64_t)lba + count) <= dev->sector_count;
}

int block_read(const char* device, uint32_t lba, uint16_t count, void* buffer) {
    if (!device || !buffer) return -1;

    io_lock();
    block_device_t* dev = block_get_device(device);
    if (!dev) {
        serial_printf("[block] Device not found: %s\n", device);
        io_unlock();
        return -1;
    }

    if (!dev->ops->read) {
        serial_puts("[block] Read not supported\n");
        io_unlock();
        return -1;
    }

    if (!block_range_ok(dev, lba, count)) {
        serial_printf("[block] Read out of range: %s lba=%u count=%u\n", device, lba, count);
        io_unlock();
        return -1;
    }

    int rc = dev->ops->read(dev->ctx, lba, count, buffer);
    io_unlock();
    return rc;
}

int block_write(const char* device, uint32_t lba, uint16_t count, const void* buffer) {
    if (!device || !buffer) return -1;

    io_lock();
    block_device_t* dev = block_get_device(device);
    if (!dev) {
        serial_printf("[block] Device not found: %s\n", device);
        io_unlock();
        return -1;
    }

    if (!dev->ops->write) {
        serial_puts("[block] Write not supported\n");
        io_unlock();
        return -1;
    }

    if (!block_range_ok(dev, lba, count)) {
        serial_printf("[block] Write out of range: %s lba=%u count=%u\n", device, lba, count);
        io_unlock();
        return -1;
    }

    int rc = dev->ops->write(dev->ctx, lba, count, buffer);
    io_unlock();
    return rc;
}

uint64_t block_get_size(const char* device) {
    block_device_t* dev = block_get_device(device);
    if (!dev) return 0;

    return dev->sector_count;
}

int block_sync(const char* device) {
    io_lock();
    block_device_t* dev = block_get_device(device);
    if (!dev) {
        io_unlock();
        return -1;
    }

    if (!dev->ops->sync) {
        io_unlock();
        return 0;
    }

    int rc = dev->ops->sync(dev->ctx);
    io_unlock();
    return rc;
}
