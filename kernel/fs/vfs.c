#include "vfs.h"
#include "btrfs.h"
#include "devfs.h"
#include "../serial.h"
#include "../heap.h"
#include "../string.h"
#include "../pipe.h"
#include "../task.h"
#include "../signal.h"
#include <stdint.h>
#include <stddef.h>
#include <string.h>

#define VFS_MAX_FILESYSTEMS 4

static vfs_filesystem_t* registered_fs[VFS_MAX_FILESYSTEMS];
static int fs_count = 0;

/* Simple in-memory filesystem under path prefix "/mem" */
#define MEMFS_MAX_FILES 64
#define MEMFS_PATH_PREFIX "/mem/"

typedef struct {
    int in_use;
    char path[256];
    uint8_t* data;
    uint32_t size;
    int is_dir;
    uint32_t mode;
    uint32_t uid;
    uint32_t gid;
} memfs_file_t;

static memfs_file_t memfs_files[MEMFS_MAX_FILES];

typedef struct {
    int in_use;
    int is_memfs;
    uint32_t pos;
    int mem_index; /* index into memfs_files if is_memfs */
    intptr_t btrfs_fd;  /* underlying fd if btrfs, or device path pointer */
} vfs_open_t;

#define VFS_MAX_OPEN 64
static vfs_open_t vfs_open_table[VFS_MAX_OPEN];

void vfs_init(void) {
    serial_puts("[vfs] Initializing Virtual Filesystem Layer\n");
    memset(registered_fs, 0, sizeof(registered_fs));
    fs_count = 0;
    memset(memfs_files, 0, sizeof(memfs_files));
    memset(vfs_open_table, 0, sizeof(vfs_open_table));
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
    
    serial_printf("[vfs] Opening: %s\n", path);
    
    /* Check devfs */
    extern int devfs_is_device(const char* path);
    if (devfs_is_device(path)) {
        /* Device files: store path pointer in btrfs_fd for later lookup */
        for (int fd = 0; fd < VFS_MAX_OPEN; fd++) {
            if (!vfs_open_table[fd].in_use) {
                vfs_open_table[fd].in_use = 1;
                vfs_open_table[fd].is_memfs = 2; /* Mark as device */
                vfs_open_table[fd].pos = 0;
                vfs_open_table[fd].mem_index = -1;
                vfs_open_table[fd].btrfs_fd = (intptr_t)path;
                return fd;
            }
        }
        return -1;
    }
    
    /* Check memfs */
    if (strncmp(path, MEMFS_PATH_PREFIX, 5) == 0) {
        for (int i = 0; i < MEMFS_MAX_FILES; i++) {
            if (memfs_files[i].in_use && strcmp(memfs_files[i].path, path) == 0) {
                if (memfs_files[i].is_dir) {
                    serial_puts("[vfs] open: cannot open directory\n");
                    return -1;
                }
                for (int fd = 0; fd < VFS_MAX_OPEN; fd++) {
                    if (!vfs_open_table[fd].in_use) {
                        vfs_open_table[fd].in_use = 1;
                        vfs_open_table[fd].is_memfs = 1;
                        vfs_open_table[fd].pos = 0;
                        vfs_open_table[fd].mem_index = i;
                        vfs_open_table[fd].btrfs_fd = -1;
                        return fd;
                    }
                }
                return -1;
            }
        }
        serial_puts("[vfs] memfs: file not found\n");
        return -1;
    }
    /* Fallback: btrfs */
    {
        int bfd = btrfs_open(path);
        if (bfd < 0) return -1;
        for (int fd = 0; fd < VFS_MAX_OPEN; fd++) {
            if (!vfs_open_table[fd].in_use) {
                vfs_open_table[fd].in_use = 1;
                vfs_open_table[fd].is_memfs = 0;
                vfs_open_table[fd].pos = 0;
                vfs_open_table[fd].mem_index = -1;
                vfs_open_table[fd].btrfs_fd = bfd;
                return fd;
            }
        }
        return -1;
    }
}

int vfs_close(int fd) {
    if (fd < 0) return -1;
    if (fd >= 0 && fd < VFS_MAX_OPEN && vfs_open_table[fd].in_use) {
        if (!vfs_open_table[fd].is_memfs && vfs_open_table[fd].btrfs_fd >= 0) {
            btrfs_close_file((int)vfs_open_table[fd].btrfs_fd);
        }
        vfs_open_table[fd].in_use = 0;
        return 0;
    }
    
    /* Check pipe FDs only after VFS lookup misses */
    extern int is_pipe_fd(int fd);
    extern pipe_t pipes[64];
    if (is_pipe_fd(fd)) {
        int pipe_id = fd >> 1;
        int is_write = fd & 1;
        pipe_close_end(&pipes[pipe_id], is_write);
        return 0;
    }
    
    return -1;
}

int vfs_read(int fd, void* buffer, uint32_t size) {
    if (fd < 0 || !buffer) return -1;
    
    if (fd >= 0 && fd < VFS_MAX_OPEN && vfs_open_table[fd].in_use) {
        /* Handle device files */
        if (vfs_open_table[fd].is_memfs == 2) {
            const char* path = (const char*)vfs_open_table[fd].btrfs_fd;
            extern int devfs_read(const char* path, void* buffer, uint32_t size);
            return devfs_read(path, buffer, size);
        }
        
        if (vfs_open_table[fd].is_memfs) {
            memfs_file_t* f = &memfs_files[vfs_open_table[fd].mem_index];
            if (f->is_dir) return -1;
            uint32_t pos = vfs_open_table[fd].pos;
            uint32_t avail = (pos < f->size) ? (f->size - pos) : 0;
            uint32_t to_copy = (size < avail) ? size : avail;
            if (to_copy == 0) return 0;
            memcpy(buffer, f->data + pos, to_copy);
            vfs_open_table[fd].pos += to_copy;
            return (int)to_copy;
        } else {
            return btrfs_read((int)vfs_open_table[fd].btrfs_fd, buffer, size);
        }
    }
    
    /* Check pipe FDs only after VFS lookup misses */
    extern int is_pipe_fd(int fd);
    extern pipe_t pipes[64];
    if (is_pipe_fd(fd)) {
        int pipe_id = fd >> 1;
        return pipe_read(&pipes[pipe_id], buffer, size);
    }
    
    return -1;
}

int vfs_write(int fd, const void* buffer, uint32_t size) {
    if (fd < 0 || !buffer) return -1;

    if (fd >= 0 && fd < VFS_MAX_OPEN && vfs_open_table[fd].in_use) {
        /* Handle device files */
        if (vfs_open_table[fd].is_memfs == 2) {
            const char* path = (const char*)vfs_open_table[fd].btrfs_fd;
            extern int devfs_write(const char* path, const void* buffer, uint32_t size);
            return devfs_write(path, buffer, size);
        }

        if (vfs_open_table[fd].is_memfs) {
            memfs_file_t* f = &memfs_files[vfs_open_table[fd].mem_index];
            if (f->is_dir) return -1;
            uint32_t newsize = vfs_open_table[fd].pos + size;
            if (newsize < vfs_open_table[fd].pos || newsize < size) return -1;
            uint8_t* nd = (uint8_t*)malloc(newsize);
            if (!nd) return -1;
            if (f->data && f->size) memcpy(nd, f->data, f->size);
            memcpy(nd + vfs_open_table[fd].pos, buffer, size);
            if (f->data) free(f->data);
            f->data = nd;
            f->size = newsize;
            vfs_open_table[fd].pos += size;
            return (int)size;
        } else {
            serial_puts("[vfs] write: underlying fs is read-only\n");
            return -1;
        }
    }

    /* Check pipe FDs only after VFS lookup misses */
    extern int is_pipe_fd(int fd);
    extern pipe_t pipes[64];
    if (is_pipe_fd(fd)) {
        int pipe_id = fd >> 1;
        int result = pipe_write(&pipes[pipe_id], buffer, size);
        if (result < 0) {
            task_t* cur = task_current();
            if (cur) signal_send(cur->pid, 13);
        }
        return result;
    }

    return -1;
}

int vfs_stat(const char* path, vfs_stat_t* stat) {
    if (!path || !stat) return -1;
    if (strncmp(path, MEMFS_PATH_PREFIX, 5) == 0) {
        for (int i = 0; i < MEMFS_MAX_FILES; i++) {
            if (memfs_files[i].in_use && strcmp(memfs_files[i].path, path) == 0) {
                memset(stat, 0, sizeof(*stat));
                stat->mode = memfs_files[i].mode;
                stat->size = memfs_files[i].size;
                stat->nlink = 1;
                stat->uid = memfs_files[i].uid;
                stat->gid = memfs_files[i].gid;
                return 0;
            }
        }
        if (strcmp(path, "/mem") == 0 || strcmp(path, "/mem/") == 0) {
            memset(stat, 0, sizeof(*stat));
            stat->mode = VFS_TYPE_DIR | 0755;
            stat->nlink = 1;
            return 0;
        }
        return -1;
    }
    /* Delegate to btrfs */
    btrfs_inode_item_t ino;
    if (btrfs_stat(path, &ino) != 0) return -1;
    memset(stat, 0, sizeof(*stat));
    stat->mode = ino.mode;
    stat->uid = ino.uid;
    stat->gid = ino.gid;
    stat->size = ino.size;
    stat->nlink = ino.nlink;
    return 0;
}

/* Internal: create an empty memfs entry (file or dir) */
static int memfs_create(const char* path, int is_dir, uint32_t mode) {
    if (!path || strncmp(path, MEMFS_PATH_PREFIX, 5) != 0) return -1;
    for (int i = 0; i < MEMFS_MAX_FILES; i++) {
        if (memfs_files[i].in_use && strcmp(memfs_files[i].path, path) == 0) {
            return 0; /* already exists */
        }
    }
    for (int i = 0; i < MEMFS_MAX_FILES; i++) {
        if (!memfs_files[i].in_use) {
            memfs_files[i].in_use = 1;
            strncpy(memfs_files[i].path, path, sizeof(memfs_files[i].path) - 1);
            memfs_files[i].path[sizeof(memfs_files[i].path) - 1] = '\0';
            memfs_files[i].data = NULL;
            memfs_files[i].size = 0;
            memfs_files[i].is_dir = is_dir;
            memfs_files[i].mode = mode ? mode : (is_dir ? (VFS_TYPE_DIR | 0755) : (VFS_TYPE_FILE | 0644));
            memfs_files[i].uid = 0;
            memfs_files[i].gid = 0;
            serial_printf("[memfs] created: %s (%s)\n", path, is_dir ? "dir" : "file");
            return 0;
        }
    }
    return -1;
}

/* Internal: remove a memfs file */
static int memfs_unlink(const char* path) {
    if (!path || strncmp(path, MEMFS_PATH_PREFIX, 5) != 0) return -1;
    for (int i = 0; i < MEMFS_MAX_FILES; i++) {
        if (memfs_files[i].in_use && strcmp(memfs_files[i].path, path) == 0) {
            if (memfs_files[i].is_dir) {
                /* Ensure directory empty */
                size_t plen = strlen(path);
                for (int j = 0; j < MEMFS_MAX_FILES; j++) {
                    if (memfs_files[j].in_use && j != i && strncmp(memfs_files[j].path, path, plen) == 0) {
                        serial_puts("[memfs] rmdir failed: directory not empty\n");
                        return -1;
                    }
                }
            }
            if (memfs_files[i].data) free(memfs_files[i].data);
            memset(&memfs_files[i], 0, sizeof(memfs_file_t));
            serial_printf("[memfs] removed: %s\n", path);
            return 0;
        }
    }
    return -1;
}

int vfs_unlink(const char* path) {
    if (!path) return -1;
    if (strncmp(path, MEMFS_PATH_PREFIX, 5) == 0) {
        return memfs_unlink(path);
    }
    serial_puts("[vfs] unlink: underlying fs is read-only\n");
    return -1;
}

int vfs_readdir(const char* path) {
    if (!path) return -1;
    if (strncmp(path, MEMFS_PATH_PREFIX, 5) == 0) {
        serial_printf("[memfs] Listing %s\n", path);
        size_t plen = strlen(path);
        char prefix[256];
        strncpy(prefix, path, sizeof(prefix)-1);
        prefix[sizeof(prefix)-1] = '\0';
        plen = strlen(prefix);
        if (plen > 0 && prefix[plen-1] != '/') {
            if (plen < sizeof(prefix) - 2) {
                prefix[plen] = '/';
                prefix[plen+1] = '\0';
                plen++;
            }
        }
        for (int i = 0; i < MEMFS_MAX_FILES; i++) {
            if (!memfs_files[i].in_use) continue;
            if (strncmp(memfs_files[i].path, prefix, plen) != 0) continue;
            const char* rest = memfs_files[i].path + plen;
            const char* slash = strchr(rest, '/');
            if (slash && slash[1] != '\0') continue; /* only direct children */
            serial_printf("[memfs]  - %s (size=%d)%s\n", rest, memfs_files[i].size,
                          memfs_files[i].is_dir ? " [dir]" : "");
        }
        return 0;
    }
    return btrfs_readdir(path);
}

/* Public helper for creating memfs files */
int vfs_create_mem(const char* path, int is_dir, uint32_t mode) {
    return memfs_create(path, is_dir, mode);
}

int vfs_mkdir(const char* path, uint32_t mode) {
    return memfs_create(path, 1, mode ? mode : (VFS_TYPE_DIR | 0755));
}
