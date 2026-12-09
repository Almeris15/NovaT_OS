/* S5 VM-only persistent data volume. See <fs/persist.h> for the layout. */

#include <fs/persist.h>
#include <fs/btrfs.h>
#include <fs/vfs.h>
#include <drivers/block.h>
#include <drivers/serial.h>
#include <lib/string.h>
#include <mm/heap.h>

#ifndef VM_STORAGE_READONLY
#define VM_STORAGE_READONLY 0
#endif

#define PERSIST_MOUNT_PATH  "/persist"
#define PERSIST_INIT_PATH   "/persist/init"
#define PERSIST_INIT_SOURCE "/bin/persist_init"
#define PERSIST_INIT_MAX    (128u * 1024u)

static void* init_image;
static size_t init_image_size;

/* The boot image uses IDE index 0; the data volume is the second disk exposed
 * by either the ATA or AHCI driver. The raw-device layout is intentional: it
 * keeps the replaceable boot image and the persistent data image independent. */
static const char* find_data_device(void) {
    for (int i = 0; i < block_get_count(); i++) {
        const char* name = block_get_name(i);
        if (name && (strcmp(name, "ahci1") == 0 || strcmp(name, "ata1") == 0)) {
            return name;
        }
    }
    return NULL;
}

int persist_mount(void) {
    btrfs_set_mount_path(PERSIST_MOUNT_PATH);

    const char* device = find_data_device();
    if (!device) {
        serial_puts("[vm-storage] no persistent volume (second disk); recovery shell\n");
        return -1;
    }

#if VM_STORAGE_READONLY
    if (btrfs_mount(device) != 0) {
#else
    if (btrfs_mount_rw(device) != 0) {
#endif
        serial_puts("[vm-storage] volume rejected; recovery shell\n");
        return -1;
    }

#if VM_STORAGE_READONLY
    serial_printf("[vm-storage] mounted %s read-only at %s\n", device,
                  PERSIST_MOUNT_PATH);
#else
    serial_printf("[vm-storage] mounted %s read-write at %s\n", device,
                  PERSIST_MOUNT_PATH);
#endif
    return 0;
}

/* Read a whole memfs file (the packaged init) into a heap buffer. */
static int read_source(const char* path, void** out, size_t* out_size) {
    vfs_stat_t st;
    if (vfs_stat(path, &st) != 0) return -1;
    if (st.size == 0 || st.size > PERSIST_INIT_MAX) return -1;

    uint8_t* buffer = (uint8_t*)malloc((uint32_t)st.size);
    if (!buffer) return -1;

    int fd = vfs_open(path);
    if (fd < 0) {
        free(buffer);
        return -1;
    }

    size_t total = 0;
    while (total < st.size) {
        int n = vfs_read(fd, buffer + total, (uint32_t)(st.size - total));
        if (n <= 0) break;
        total += (size_t)n;
    }
    vfs_close(fd);

    if (total != st.size) {
        free(buffer);
        return -1;
    }

    *out = buffer;
    *out_size = st.size;
    return 0;
}

/* Copy the packaged init to the persistent volume on the first boot. */
static int install_init(void) {
    void* image = NULL;
    size_t size = 0;
    if (read_source(PERSIST_INIT_SOURCE, &image, &size) != 0) {
        serial_puts("[vm-storage] packaged init image is unavailable\n");
        return -1;
    }

    if (btrfs_create(PERSIST_INIT_PATH, VFS_TYPE_FILE | 0644) != 0) {
        serial_puts("[vm-storage] cannot create /persist/init\n");
        free(image);
        return -1;
    }

    int fd = btrfs_open(PERSIST_INIT_PATH);
    if (fd < 0) {
        serial_puts("[vm-storage] cannot open /persist/init\n");
        free(image);
        return -1;
    }

    int written = btrfs_write(fd, image, (uint32_t)size);
    btrfs_close_file(fd);
    free(image);

    if (written != (int)size) {
        serial_puts("[vm-storage] cannot write /persist/init\n");
        return -1;
    }

    serial_printf("[vm-storage] installed /persist/init (%llu bytes)\n",
                  (unsigned long long)size);
    return 0;
}

static int load_init(void) {
    btrfs_inode_item_t inode;
    if (btrfs_stat(PERSIST_INIT_PATH, &inode) != 0) return -1;
    if (inode.size == 0 || inode.size > PERSIST_INIT_MAX) return -1;

    uint8_t* image = (uint8_t*)malloc((uint32_t)inode.size);
    if (!image) return -1;

    int fd = btrfs_open(PERSIST_INIT_PATH);
    if (fd < 0) {
        free(image);
        return -1;
    }

    size_t total = 0;
    while (total < inode.size) {
        int n = btrfs_read(fd, image + total, (uint32_t)(inode.size - total));
        if (n <= 0) break;
        total += (size_t)n;
    }
    btrfs_close_file(fd);

    if (total != inode.size ||
        image[0] != 0x7F || image[1] != 'E' ||
        image[2] != 'L' || image[3] != 'F') {
        free(image);
        return -1;
    }

    init_image = image;
    init_image_size = total;
    serial_printf("[vm-storage] init loaded from /persist (%llu bytes)\n",
                  (unsigned long long)total);
    return 0;
}

int persist_prepare_init(void) {
    btrfs_inode_item_t inode;
    if (btrfs_stat(PERSIST_INIT_PATH, &inode) != 0) {
        if (install_init() != 0) {
            serial_puts("[vm-storage] init unavailable; recovery shell\n");
            return -1;
        }
    }

    if (load_init() != 0) {
        serial_puts("[vm-storage] init unavailable; recovery shell\n");
        return -1;
    }
    return 0;
}

const void* persist_init_image(size_t* size) {
    if (size) *size = init_image_size;
    return init_image;
}
