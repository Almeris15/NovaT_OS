#include <drivers/block.h>
#include <drivers/serial.h>
#include <mm/heap.h>
#include <string.h>

#define BLOCK_MAX_DEVICES 4

static block_device_t* devices[BLOCK_MAX_DEVICES];
static int device_count = 0;

void block_init(void) {
    serial_puts("[block] Initializing block device layer\n");
    memset(devices, 0, sizeof(devices));
    device_count = 0;
}

int block_register(const char* name, block_ops_t* ops, uint32_t sector_size) {
    if (!name || !ops) return -1;
    
    if (device_count >= BLOCK_MAX_DEVICES) {
        serial_puts("[block] Too many block devices\n");
        return -1;
    }
    
    block_device_t* dev = (block_device_t*)malloc(sizeof(block_device_t));
    if (!dev) return -1;
    
    dev->name = name;
    dev->ops = ops;
    dev->sector_size = sector_size;
    
    if (ops->get_size) {
        dev->sector_count = ops->get_size();
    }
    
    devices[device_count++] = dev;

    serial_puts("[block] Registered block device: ");
    serial_puts(name);
    serial_puts(" sectors=");
    /* Print sector count manually */
    {
        char buf[24];
        int idx = 0;
        uint64_t sc = dev->sector_count;
        if (sc == 0) buf[idx++] = '0';
        while (sc > 0) { buf[idx++] = '0' + (sc % 10); sc /= 10; }
        for (int i = idx - 1; i >= 0; i--) serial_putc(buf[i]);
    }
    serial_puts("\n");

    return 0;
}

static block_device_t* block_get_device(const char* name) {
    for (int i = 0; i < device_count; i++) {
        if (devices[i] && strcmp(devices[i]->name, name) == 0) {
            return devices[i];
        }
    }
    return NULL;
}

int block_read(const char* device, uint32_t lba, uint16_t count, void* buffer) {
    if (!device || !buffer) return -1;
    
    block_device_t* dev = block_get_device(device);
    if (!dev) {
        serial_printf("[block] Device not found: %s\n", device);
        return -1;
    }
    
    if (!dev->ops->read) {
        serial_puts("[block] Read not supported\n");
        return -1;
    }
    
    return dev->ops->read(lba, count, buffer);
}

int block_write(const char* device, uint32_t lba, uint16_t count, const void* buffer) {
    if (!device || !buffer) return -1;
    
    block_device_t* dev = block_get_device(device);
    if (!dev) {
        serial_printf("[block] Device not found: %s\n", device);
        return -1;
    }
    
    if (!dev->ops->write) {
        serial_puts("[block] Write not supported\n");
        return -1;
    }
    
    return dev->ops->write(lba, count, (void*)buffer);
}

uint64_t block_get_size(const char* device) {
    block_device_t* dev = block_get_device(device);
    if (!dev) return 0;
    
    return dev->sector_count;
}

int block_sync(const char* device) {
    block_device_t* dev = block_get_device(device);
    if (!dev) return -1;
    
    if (!dev->ops->sync) return 0;
    
    return dev->ops->sync();
}
