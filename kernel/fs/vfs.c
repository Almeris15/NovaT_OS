#include "vfs.h"
#include "btrfs.h"
#include "../serial.h"
#include "../heap.h"
#include "../string.h"

#define VFS_MAX_FILESYSTEMS 4

static vfs_filesystem_t* registered_fs[VFS_MAX_FILESYSTEMS];
static int fs_count = 0;

void vfs_init(void) {
    serial_puts("[vfs] Initializing Virtual Filesystem Layer\n");
    memset(registered_fs, 0, sizeof(registered_fs));
    fs_count = 0;
}

int vfs_register(const char* name, vfs_ops_t* ops) {
    if (!name || !ops) return -1;
    
    if (fs_count >= VFS_MAX_FILESYSTEMS) {
        serial_puts("[vfs] Too many filesystems registered\n");
        return -1;
    }
    
    vfs_filesystem_t* fs = (vfs_filesystem_t*)malloc(sizeof(vfs_filesystem_t));
    if (!fs) return -1;
    
    fs->name = name;
    fs->ops = ops;
    
    registered_fs[fs_count++] = fs;
    serial_printf("[vfs] Registered filesystem: %s\n", name);
    
    return 0;
}

int vfs_mount(const char* path, const char* fstype, const char* device) {
    if (!fstype || !device) return -1;
    
    serial_printf("[vfs] Mounting %s on %s (device=%s)\n", fstype, path, device);
    
    /* Find filesystem */
    for (int i = 0; i < fs_count; i++) {
        if (strcmp(registered_fs[i]->name, fstype) == 0) {
            if (registered_fs[i]->ops->mount) {
                return registered_fs[i]->ops->mount(device);
            }
        }
    }
    
    serial_printf("[vfs] Filesystem not found: %s\n", fstype);
    return -1;
}

int vfs_open(const char* path) {
    if (!path) return -1;
    
    /* For now, assume btrfs is mounted and delegate to it */
    /* TODO: Implement proper path resolution and filesystem selection */
    serial_printf("[vfs] Opening: %s\n", path);
    return btrfs_open(path);
}

int vfs_close(int fd) {
    if (fd < 0) return -1;
    
    serial_printf("[vfs] Closing fd %d\n", fd);
    return 0;
}

int vfs_read(int fd, void* buffer, uint32_t size) {
    if (fd < 0 || !buffer) return -1;
    return btrfs_read(fd, buffer, size);
}

int vfs_write(int fd, const void* buffer, uint32_t size) {
    if (fd < 0 || !buffer) return -1;
    
    return 0;  /* Placeholder */
}

int vfs_stat(const char* path, vfs_stat_t* stat) {
    if (!path || !stat) return -1;
    btrfs_inode_item_t ino;
    if (btrfs_stat(path, &ino) != 0) return -1;
    memset(stat, 0, sizeof(*stat));
    stat->inode = 0; /* We don't expose directly here */
    stat->mode = ino.mode;
    stat->uid = ino.uid;
    stat->gid = ino.gid;
    stat->size = ino.size;
    stat->nlink = ino.nlink;
    return 0;
}
