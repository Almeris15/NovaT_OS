#include <fs/vfs.h>
#include <fs/btrfs.h>
#include <fs/devfs.h>
#include <drivers/serial.h>
#include <mm/heap.h>
#include <lib/string.h>
#include <task/pipe.h>
#include <task/task.h>
#include <task/signal.h>
#include <stdint.h>
#include <stddef.h>

#define VFS_MAX_FILESYSTEMS 4

static vfs_filesystem_t* registered_fs[VFS_MAX_FILESYSTEMS];
static int fs_count = 0;

/* Simple in-memory filesystem under "/mem", "/bin", and read-only "/sys". */
#define MEMFS_MAX_FILES 64
#define MEMFS_PATH_PREFIX "/mem/"
#define MEMFS_BIN_PREFIX "/bin/"
#define MEMFS_SYS_PREFIX "/sys/"

static int memfs_is_path(const char* path) {
    return path && (strncmp(path, MEMFS_PATH_PREFIX, 5) == 0 ||
                    strncmp(path, MEMFS_BIN_PREFIX, 5) == 0 ||
                    strncmp(path, MEMFS_SYS_PREFIX, 5) == 0 ||
                    strcmp(path, "/sys") == 0);
}

int vfs_is_memfs_path(const char* path) {
    return memfs_is_path(path);
}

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

/* ============================================================
 * VFS operations for memfs (/mem in-memory filesystem)
 * Actual file I/O is handled by vfs.c's hardcoded /mem/ path
 * detection; these ops provide the mount hook and stubs.
 * ============================================================ */

/* Forward declaration: defined later in this file */
static int memfs_create(const char* path, int is_dir, uint32_t mode);

static int memfs_vfs_mount(const char* device) {
    (void)device;
    /* Ensure the /mem root directory exists */
    memfs_create("/mem", 1, VFS_TYPE_DIR | 0755);
    serial_puts("[vfs] mounted /mem (memfs)\n");
    return 0;
}

static int memfs_vfs_unmount(void) {
    return -1;
}

static int memfs_vfs_open(const char* path) {
    (void)path;
    /* /mem/ file lookup is handled by vfs_open via MEMFS_PATH_PREFIX */
    return 0;
}

static int memfs_vfs_read(int fd, void* buffer, uint32_t size) {
    (void)fd;
    (void)buffer;
    (void)size;
    return -1;
}

static int memfs_vfs_write(int fd, const void* buffer, uint32_t size) {
    (void)fd;
    (void)buffer;
    (void)size;
    return -1;
}

static int memfs_vfs_stat(const char* path, vfs_stat_t* stat) {
    (void)path;
    (void)stat;
    return -1;
}

static int memfs_vfs_readdir(const char* path) {
    (void)path;
    return -1;
}

static int memfs_vfs_mkdir(const char* path, uint32_t mode) {
    (void)path;
    (void)mode;
    return -1;
}

static int memfs_vfs_rmdir(const char* path) {
    (void)path;
    return -1;
}

static int memfs_vfs_unlink(const char* path) {
    (void)path;
    return -1;
}

static int memfs_vfs_close(int fd) {
    (void)fd;
    return -1;
}

static vfs_ops_t memfs_ops = {
    .mount = memfs_vfs_mount,
    .unmount = memfs_vfs_unmount,
    .open = memfs_vfs_open,
    .close = memfs_vfs_close,
    .read = memfs_vfs_read,
    .write = memfs_vfs_write,
    .stat = memfs_vfs_stat,
    .readdir = memfs_vfs_readdir,
    .mkdir = memfs_vfs_mkdir,
    .rmdir = memfs_vfs_rmdir,
    .unlink = memfs_vfs_unlink,
};

typedef struct {
    int in_use;
    int is_memfs;
    int access_mode;
    uint64_t pos;
    int mem_index; /* index into memfs_files if is_memfs */
    intptr_t btrfs_fd;  /* underlying fd if btrfs, or device path pointer */
    char path[256];      /* path used to open the file (for mmap identity) */
    int stat_valid;
    vfs_stat_t stat_snapshot;
} vfs_open_t;

#define VFS_MAX_OPEN 64
static vfs_open_t vfs_open_table[VFS_MAX_OPEN];

static void vfs_capture_open_stat(vfs_open_t* fd) {
    fd->stat_valid = fd->path[0] != '\0' &&
                     vfs_stat(fd->path, &fd->stat_snapshot) == 0;
}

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

static int vfs_open_internal(const char* path, int access_mode) {
    if (!path) return -1;
    
    serial_printf("[vfs] Opening: %s\n", path);
    
    /* Check devfs */
    extern int devfs_is_device(const char* path);
    if (devfs_is_device(path)) {
        /* Device files: the descriptor keeps its own copy of the device path.
         * The caller's buffer is transient (syscall stack), so storing the
         * pointer would leave a dangling reference after the syscall returns. */
        for (int fd = 3; fd < VFS_MAX_OPEN; fd++) {
            if (!vfs_open_table[fd].in_use) {
                memset(&vfs_open_table[fd], 0, sizeof(vfs_open_table[fd]));
                vfs_open_table[fd].in_use = 1;
                vfs_open_table[fd].is_memfs = 2; /* Mark as device */
                vfs_open_table[fd].access_mode = access_mode;
                vfs_open_table[fd].pos = 0;
                vfs_open_table[fd].mem_index = -1;
                vfs_open_table[fd].btrfs_fd = -1;
                strlcpy(vfs_open_table[fd].path, path,
                        sizeof(vfs_open_table[fd].path));
                vfs_open_table[fd].stat_snapshot.mode = VFS_TYPE_CHAR | 0666;
                vfs_open_table[fd].stat_snapshot.nlink = 1;
                vfs_open_table[fd].stat_valid = 1;
                return fd;
            }
        }
        return -1;
    }
    
    /* Check memfs */
    if (memfs_is_path(path)) {
        for (int i = 0; i < MEMFS_MAX_FILES; i++) {
            if (memfs_files[i].in_use && strcmp(memfs_files[i].path, path) == 0) {
                if (memfs_files[i].is_dir) {
                    serial_puts("[vfs] open: cannot open directory\n");
                    return -1;
                }
                for (int fd = 3; fd < VFS_MAX_OPEN; fd++) {
                    if (!vfs_open_table[fd].in_use) {
                        memset(&vfs_open_table[fd], 0,
                               sizeof(vfs_open_table[fd]));
                        vfs_open_table[fd].in_use = 1;
                        vfs_open_table[fd].is_memfs = 1;
                        vfs_open_table[fd].access_mode = access_mode;
                        vfs_open_table[fd].pos = 0;
                        vfs_open_table[fd].mem_index = i;
                        vfs_open_table[fd].btrfs_fd = -1;
                        strlcpy(vfs_open_table[fd].path, path,
                                sizeof(vfs_open_table[fd].path));
                        vfs_capture_open_stat(&vfs_open_table[fd]);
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
        for (int fd = 3; fd < VFS_MAX_OPEN; fd++) {
            if (!vfs_open_table[fd].in_use) {
                memset(&vfs_open_table[fd], 0, sizeof(vfs_open_table[fd]));
                vfs_open_table[fd].in_use = 1;
                vfs_open_table[fd].is_memfs = 0;
                vfs_open_table[fd].access_mode = access_mode;
                vfs_open_table[fd].pos = 0;
                vfs_open_table[fd].mem_index = -1;
                vfs_open_table[fd].btrfs_fd = bfd;
                strlcpy(vfs_open_table[fd].path, path,
                        sizeof(vfs_open_table[fd].path));
                vfs_capture_open_stat(&vfs_open_table[fd]);
                return fd;
            }
        }
        btrfs_close_file(bfd);
        return -1;
    }
}

int vfs_open(const char* path) {
    return vfs_open_internal(path, 2);
}

int vfs_open_mode(const char* path, int access_mode) {
    if (access_mode < 0 || access_mode > 2) return -1;
    return vfs_open_internal(path, access_mode);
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
    
    int pipe_id = pipe_fd_id(fd);
    if (pipe_id >= 0) {
        pipe_close_end(&pipes[pipe_id], pipe_fd_is_write(fd));
        return 0;
    }
    
    return -1;
}

int vfs_read(int fd, void* buffer, uint32_t size) {
    if (fd < 0 || !buffer) return -1;
    
    if (fd >= 0 && fd < VFS_MAX_OPEN && vfs_open_table[fd].in_use) {
        if (vfs_open_table[fd].access_mode == 1) return -1;
        /* Handle device files */
        if (vfs_open_table[fd].is_memfs == 2) {
            extern int devfs_read(const char* path, void* buffer, uint32_t size);
            return devfs_read(vfs_open_table[fd].path, buffer, size);
        }
        
        if (vfs_open_table[fd].is_memfs) {
            memfs_file_t* f = &memfs_files[vfs_open_table[fd].mem_index];
            if (f->is_dir) return -1;
            uint64_t pos = vfs_open_table[fd].pos;
            uint32_t avail = (pos < f->size) ? (uint32_t)(f->size - pos) : 0;
            uint32_t to_copy = (size < avail) ? size : avail;
            if (to_copy == 0) return 0;
            memcpy(buffer, f->data + (uint32_t)pos, to_copy);
            vfs_open_table[fd].pos += to_copy;
            return (int)to_copy;
        } else {
            int bfd = (int)vfs_open_table[fd].btrfs_fd;
            int n = btrfs_read(bfd, buffer, size);
            if (n >= 0) vfs_open_table[fd].pos = open_files[bfd].position;
            return n;
        }
    }
    
    int pipe_id = pipe_fd_id(fd);
    if (pipe_id >= 0) {
        if (pipe_fd_is_write(fd)) return -1;
        return pipe_read(&pipes[pipe_id], buffer, size);
    }
    
    return -1;
}

int vfs_write(int fd, const void* buffer, uint32_t size) {
    if (fd < 0 || !buffer) return -1;

    if (fd >= 0 && fd < VFS_MAX_OPEN && vfs_open_table[fd].in_use) {
        if (vfs_open_table[fd].access_mode == 0) return -1;
        /* Handle device files */
        if (vfs_open_table[fd].is_memfs == 2) {
            extern int devfs_write(const char* path, const void* buffer, uint32_t size);
            return devfs_write(vfs_open_table[fd].path, buffer, size);
        }

        if (vfs_open_table[fd].is_memfs) {
            memfs_file_t* f = &memfs_files[vfs_open_table[fd].mem_index];
            if (f->is_dir) return -1;
            if (!(f->mode & 0222U)) return -1;
            if (size == 0) return 0;
            uint64_t pos = vfs_open_table[fd].pos;
            uint64_t write_end = pos + size;
            if (write_end < pos || write_end > 0xFFFFFFFFULL) return -1;
            uint32_t newsize = write_end > f->size ? (uint32_t)write_end : f->size;
            uint8_t* nd = (uint8_t*)malloc(newsize);
            if (!nd) return -1;
            if (f->data && f->size) memcpy(nd, f->data, f->size);
            if (pos > f->size) memset(nd + f->size, 0, (uint32_t)(pos - f->size));
            memcpy(nd + (uint32_t)pos, buffer, size);
            if (f->data) free(f->data);
            f->data = nd;
            f->size = newsize;
            vfs_open_table[fd].pos = write_end;
            vfs_open_table[fd].stat_snapshot.size = newsize;
            return (int)size;
        } else {
            /* Route writes to the Btrfs data path (S3: journaled, checksummed). */
            int bfd = (int)vfs_open_table[fd].btrfs_fd;
            int n = btrfs_write(bfd, buffer, size);
            if (n >= 0) {
                vfs_open_table[fd].pos = open_files[bfd].position;
                if (vfs_open_table[fd].stat_valid)
                    vfs_open_table[fd].stat_snapshot.size = open_files[bfd].size;
            }
            return n;
        }
    }

    int pipe_id = pipe_fd_id(fd);
    if (pipe_id >= 0) {
        if (!pipe_fd_is_write(fd)) return -1;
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
    /* Device nodes report character-device metadata so callers (including
     * openat's O_CREAT probe) can distinguish an existing device from a
     * missing file. */
    extern int devfs_is_device(const char* path);
    if (devfs_is_device(path)) {
        memset(stat, 0, sizeof(*stat));
        stat->mode = VFS_TYPE_CHAR | 0666;
        stat->nlink = 1;
        return 0;
    }
    if (memfs_is_path(path)) {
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
        if (strcmp(path, "/mem") == 0 || strcmp(path, "/mem/") == 0 ||
            strcmp(path, "/bin") == 0 || strcmp(path, "/bin/") == 0 ||
            strcmp(path, "/sys") == 0 || strcmp(path, "/sys/") == 0) {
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
    if (!memfs_is_path(path)) return -1;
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
    if (!memfs_is_path(path)) return -1;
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
    if (memfs_is_path(path)) {
        return memfs_unlink(path);
    }
    return btrfs_unlink(path);
}

int vfs_create(const char* path, uint32_t mode) {
    if (!path) return -1;
    if (memfs_is_path(path)) {
        return memfs_create(path, 0, mode ? mode : (VFS_TYPE_FILE | 0644));
    }
    return btrfs_create(path, VFS_TYPE_FILE | (mode & 0777));
}

int vfs_truncate(const char* path, uint64_t size) {
    if (!path) return -1;
    if (memfs_is_path(path)) return -1;
    return btrfs_truncate(path, size);
}

int vfs_rename(const char* oldpath, const char* newpath) {
    if (!oldpath || !newpath) return -1;
    if (memfs_is_path(oldpath) || memfs_is_path(newpath)) {
        /* memfs has no rename operation yet. */
        return -1;
    }
    return btrfs_rename(oldpath, newpath);
}

int vfs_chmod(const char* path, uint32_t permissions) {
    if (!path || (permissions & ~0777u)) return -1;
    if (memfs_is_path(path)) {
        for (int i = 0; i < MEMFS_MAX_FILES; i++) {
            if (memfs_files[i].in_use &&
                strcmp(memfs_files[i].path, path) == 0) {
                memfs_files[i].mode =
                    (memfs_files[i].mode & ~0777u) | permissions;
                return 0;
            }
        }
        return -1;
    }
    return btrfs_chmod(path, permissions);
}

int vfs_readdir(const char* path) {
    if (!path) return -1;
    if (memfs_is_path(path)) {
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

int vfs_readdir_entries(const char* path, vfs_dirent_t* entries,
                        uint32_t capacity) {
    if (!path || (!entries && capacity)) return -1;
    if (memfs_is_path(path)) {
        size_t plen = strlen(path);
        char prefix[256];
        if (plen >= sizeof(prefix)) return -1;
        memcpy(prefix, path, plen + 1);
        if (plen && prefix[plen - 1] != '/') {
            if (plen + 1 >= sizeof(prefix)) return -1;
            prefix[plen++] = '/';
            prefix[plen] = '\0';
        }
        uint32_t count = 0;
        for (int i = 0; i < MEMFS_MAX_FILES; i++) {
            if (!memfs_files[i].in_use ||
                strncmp(memfs_files[i].path, prefix, plen) != 0) continue;
            const char* rest = memfs_files[i].path + plen;
            if (!*rest || strchr(rest, '/')) continue;
            if (count == capacity) return -1;
            vfs_dirent_t* entry = &entries[count++];
            memset(entry, 0, sizeof(*entry));
            entry->inode = (uint64_t)i + 1;
            entry->type = memfs_files[i].is_dir ? VFS_TYPE_DIR : VFS_TYPE_FILE;
            strncpy(entry->name, rest, sizeof(entry->name) - 1);
        }
        return (int)count;
    }
    return btrfs_readdir_entries(path, entries, capacity, sizeof(*entries));
}

/* Public helper for creating memfs files */
int vfs_create_mem(const char* path, int is_dir, uint32_t mode) {
    return memfs_create(path, is_dir, mode);
}

/* Public helper for creating a memfs file with initial contents. Used by the
 * embedded user-program archive to populate /bin at boot. */
int vfs_create_mem_blob(const char* path, const void* data, uint32_t size, uint32_t mode) {
    if (!memfs_is_path(path) || (!data && size != 0)) return -1;
    /* Allocate the copy before creating the entry so an OOM leaves no empty
     * half-created file behind in the memfs table. */
    uint8_t* copy = NULL;
    if (size) {
        copy = (uint8_t*)malloc(size);
        if (!copy) return -1;
        memcpy(copy, data, size);
    }
    int index = -1;
    for (int i = 0; i < MEMFS_MAX_FILES; i++) {
        if (memfs_files[i].in_use && strcmp(memfs_files[i].path, path) == 0) {
            index = i;
            break;
        }
    }
    if (index < 0) {
        if (memfs_create(path, 0, mode ? mode : (VFS_TYPE_FILE | 0755)) != 0) {
            if (copy) free(copy);
            return -1;
        }
        for (int i = 0; i < MEMFS_MAX_FILES; i++) {
            if (memfs_files[i].in_use && strcmp(memfs_files[i].path, path) == 0) {
                index = i;
                break;
            }
        }
        if (index < 0) {
            if (copy) free(copy);
            return -1;
        }
    }
    if (memfs_files[index].data) free(memfs_files[index].data);
    memfs_files[index].data = copy;
    memfs_files[index].size = size;
    memfs_files[index].mode = mode ? mode : (VFS_TYPE_FILE | 0755);
    return 0;
}

/* ============ musl port helpers ============ */

int64_t vfs_lseek(int fd, int64_t offset, int whence) {
    if (fd < 0 || fd >= VFS_MAX_OPEN || !vfs_open_table[fd].in_use) return -1;
    if (whence != 0 && whence != 1 && whence != 2) return -1;

    /* Device files: only allow SEEK_SET 0 */
    if (vfs_open_table[fd].is_memfs == 2) {
        if (offset == 0 && (whence == 0 || whence == 1)) return 0;
        return -1; /* ESPIPE-like */
    }

    if (vfs_open_table[fd].is_memfs) {
        memfs_file_t* f = &memfs_files[vfs_open_table[fd].mem_index];
        int64_t newpos;
        if (whence == 0) newpos = offset;
        else if (whence == 1) {
            uint64_t base = vfs_open_table[fd].pos;
            if (base > (uint64_t)INT64_MAX) return -1;
            if (offset > 0 && (uint64_t)offset > (uint64_t)INT64_MAX - base)
                return -1;
            if (offset < 0) {
                uint64_t mag = (uint64_t)(-(offset + 1)) + 1;
                if (mag > base) return -1;
                newpos = (int64_t)(base - mag);
            } else {
                newpos = (int64_t)(base + (uint64_t)offset);
            }
        } else {
            if (offset > 0 && (uint64_t)offset > (uint64_t)INT64_MAX - f->size)
                return -1;
            if (offset < 0) {
                uint64_t mag = (uint64_t)(-(offset + 1)) + 1;
                if (mag > f->size) return -1;
                newpos = (int64_t)((uint64_t)f->size - mag);
            } else {
                newpos = (int64_t)((uint64_t)f->size + (uint64_t)offset);
            }
        }
        if (newpos < 0 || (uint64_t)newpos > 0xFFFFFFFFULL) return -1;
        vfs_open_table[fd].pos = (uint64_t)newpos;
        return newpos;
    }

    /* Btrfs-backed fd: the shared descriptor owns the offset; SEEK_END uses
     * its open-time size (updated by writes). */
    {
        int bfd = (int)vfs_open_table[fd].btrfs_fd;
        if (bfd < 0 || bfd >= BTRFS_MAX_OPEN_FILES || !open_files[bfd].in_use)
            return -1;
        uint64_t base;
        if (whence == 0) base = 0;
        else if (whence == 1) base = open_files[bfd].position;
        else base = open_files[bfd].size;
        if (base > (uint64_t)INT64_MAX) return -1;
        int64_t newpos;
        if (offset > 0) {
            if ((uint64_t)offset > (uint64_t)INT64_MAX - base) return -1;
            newpos = (int64_t)(base + (uint64_t)offset);
        } else if (offset < 0) {
            uint64_t mag = (uint64_t)(-(offset + 1)) + 1;
            if (mag > base) return -1;
            newpos = (int64_t)(base - mag);
        } else {
            newpos = (int64_t)base;
        }
        if (newpos < 0) return -1;
        if (btrfs_seek(bfd, (uint64_t)newpos) != 0) return -1;
        vfs_open_table[fd].pos = (uint64_t)newpos;
        return newpos;
    }
}

int vfs_fstat(int fd, vfs_stat_t* stat) {
    if (!stat) return -1;
    /* Standard fds: report as character devices */
    if (fd == 0 || fd == 1 || fd == 2) {
        memset(stat, 0, sizeof(*stat));
        stat->mode = VFS_TYPE_CHAR | 0600;
        stat->nlink = 1;
        return 0;
    }
    if (fd < 0 || fd >= VFS_MAX_OPEN || !vfs_open_table[fd].in_use) return -1;
    /* A descriptor identifies the object opened, not the current occupant of
     * its original pathname. Keep the open-time inode metadata so rename or
     * unlink cannot make fstat report another object or fabricated defaults. */
    if (vfs_open_table[fd].stat_valid) {
        *stat = vfs_open_table[fd].stat_snapshot;
        return 0;
    }
    return -1;
}

int vfs_fd_path(int fd, char* out, uint32_t capacity) {
    if (!out || capacity == 0) return -1;
    if (fd < 0 || fd >= VFS_MAX_OPEN || !vfs_open_table[fd].in_use) return -1;
    if (vfs_open_table[fd].path[0] == '\0') return -1;
    strlcpy(out, vfs_open_table[fd].path, capacity);
    return 0;
}

int vfs_fd_is_writable(int fd) {
    if (fd < 0 || fd >= VFS_MAX_OPEN || !vfs_open_table[fd].in_use) return 0;
    return vfs_open_table[fd].access_mode != 0;
}

int vfs_fd_is_readable(int fd) {
    if (fd < 0 || fd >= VFS_MAX_OPEN || !vfs_open_table[fd].in_use) return 0;
    return vfs_open_table[fd].access_mode != 1;
}

int vfs_pread(int fd, void* buffer, uint32_t size, uint64_t offset) {
    if (fd < 0 || fd >= VFS_MAX_OPEN || !vfs_open_table[fd].in_use ||
        !buffer) return -1;
    if (vfs_open_table[fd].access_mode == 1) return -1;
    if (vfs_open_table[fd].is_memfs == 2) return -1;
    if (vfs_open_table[fd].is_memfs) {
        memfs_file_t* f = &memfs_files[vfs_open_table[fd].mem_index];
        if (f->is_dir || offset >= f->size) return 0;
        uint32_t available = f->size - (uint32_t)offset;
        uint32_t take = size < available ? size : available;
        memcpy(buffer, f->data + offset, take);
        return (int)take;
    }
    /* Btrfs fd positions are owned by the shared descriptor. Preserve the
     * underlying position while reading a mapped page, and restore it even
     * when the read reports a short/error result. */
    int bfd = (int)vfs_open_table[fd].btrfs_fd;
    if (bfd < 0 || bfd >= BTRFS_MAX_OPEN_FILES || !open_files[bfd].in_use)
        return -1;
    if (offset > open_files[bfd].size) return 0;
    uint64_t saved = open_files[bfd].position;
    if (btrfs_seek(bfd, offset) != 0) return -1;
    int n = btrfs_read(bfd, buffer, size);
    if (btrfs_seek(bfd, saved) != 0) return -1;
    return n;
}

int vfs_pwrite(int fd, const void* buffer, uint32_t size, uint64_t offset) {
    if (fd < 0 || fd >= VFS_MAX_OPEN || !vfs_open_table[fd].in_use ||
        !buffer) return -1;
    if (vfs_open_table[fd].access_mode == 0) return -1;
    if (vfs_open_table[fd].is_memfs == 2) return -1;
    if (vfs_open_table[fd].is_memfs) {
        memfs_file_t* f = &memfs_files[vfs_open_table[fd].mem_index];
        if (f->is_dir || !(f->mode & 0222U)) return -1;
        if (size == 0) return 0;
        if (offset > 0xFFFFFFFFULL - size) return -1;
        uint32_t start = (uint32_t)offset;
        uint32_t end = start + size;
        uint32_t newsize = end > f->size ? end : f->size;
        uint8_t* copy = (uint8_t*)malloc(newsize ? newsize : 1);
        if (!copy) return -1;
        if (f->size) memcpy(copy, f->data, f->size);
        if (start > f->size)
            memset(copy + f->size, 0, start - f->size);
        memcpy(copy + start, buffer, size);
        if (f->data) free(f->data);
        f->data = copy;
        f->size = newsize;
        if (vfs_open_table[fd].stat_valid)
            vfs_open_table[fd].stat_snapshot.size = newsize;
        return (int)size;
    }
    int bfd = (int)vfs_open_table[fd].btrfs_fd;
    if (bfd < 0 || bfd >= BTRFS_MAX_OPEN_FILES || !open_files[bfd].in_use)
        return -1;
    uint64_t saved = open_files[bfd].position;
    if (btrfs_seek(bfd, offset) != 0) return -1;
    int n = btrfs_write(bfd, buffer, size);
    if (vfs_open_table[fd].stat_valid && n >= 0)
        vfs_open_table[fd].stat_snapshot.size = open_files[bfd].size;
    if (btrfs_seek(bfd, saved) != 0) return -1;
    return n;
}

int vfs_dup(int oldfd) {
    if (oldfd < 0 || oldfd >= VFS_MAX_OPEN || !vfs_open_table[oldfd].in_use) return -1;
    for (int fd = 3; fd < VFS_MAX_OPEN; fd++) {
        if (!vfs_open_table[fd].in_use) {
            if (vfs_open_table[oldfd].is_memfs == 0) {
                if (btrfs_dup_file((int)vfs_open_table[oldfd].btrfs_fd) < 0)
                    return -1;
            }
            vfs_open_table[fd] = vfs_open_table[oldfd];
            vfs_open_table[fd].in_use = 1;
            return fd;
        }
    }
    return -1;
}

int vfs_dup2(int oldfd, int newfd) {
    if (oldfd < 0 || oldfd >= VFS_MAX_OPEN || !vfs_open_table[oldfd].in_use) return -1;
    if (newfd < 0 || newfd >= VFS_MAX_OPEN) return -1;
    if (oldfd == newfd) return newfd;
    if (vfs_open_table[newfd].in_use) {
        if (vfs_close(newfd) != 0) return -1;
    }
    if (vfs_open_table[oldfd].is_memfs == 0) {
        if (btrfs_dup_file((int)vfs_open_table[oldfd].btrfs_fd) < 0)
            return -1;
    }
    vfs_open_table[newfd] = vfs_open_table[oldfd];
    vfs_open_table[newfd].in_use = 1;
    return newfd;
}

int vfs_fsync(int fd) {
    if (fd == 0 || fd == 1 || fd == 2) return 0;
    if (fd < 0 || fd >= VFS_MAX_OPEN || !vfs_open_table[fd].in_use) return -1;
    if (vfs_open_table[fd].is_memfs == 0) {
        int bfd = (int)vfs_open_table[fd].btrfs_fd;
        if (bfd < 0 || bfd >= BTRFS_MAX_OPEN_FILES || !open_files[bfd].in_use)
            return -1;
        return btrfs_sync();
    }
    return 0;
}

int vfs_rmdir(const char* path) {
    if (!path) return -1;
    if (memfs_is_path(path)) {
        return memfs_unlink(path); /* memfs uses same unlink for dirs */
    }
    /* Route to the Btrfs mutation path (S2). */
    return btrfs_rmdir(path);
}

int vfs_mkdir(const char* path, uint32_t mode) {
    if (memfs_is_path(path)) {
        return memfs_create(path, 1, mode ? mode : (VFS_TYPE_DIR | 0755));
    }
    /* Route to the Btrfs mutation path (S2). */
    return btrfs_mkdir(path, mode ? mode : (VFS_TYPE_DIR | 0755));
}

/* Register memfs under VFS and mount at /mem */
int memfs_register_vfs(void) {
    vfs_register("memfs", &memfs_ops);
    return vfs_mount("/mem", "memfs", "");
}
