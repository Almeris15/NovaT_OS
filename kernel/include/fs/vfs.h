#ifndef _VFS_H
#define _VFS_H

#include <stdint.h>

/* Virtual filesystem interface */

/* File types */
typedef enum {
    VFS_TYPE_FILE = 0x8000,       /* Regular file */
    VFS_TYPE_DIR = 0x4000,        /* Directory */
    VFS_TYPE_SYMLINK = 0xA000,    /* Symbolic link */
    VFS_TYPE_BLOCK = 0x6000,      /* Block device */
    VFS_TYPE_CHAR = 0x2000,       /* Character device */
    VFS_TYPE_FIFO = 0x1000,       /* FIFO/pipe */
    VFS_TYPE_SOCKET = 0xC000,     /* Socket */
} vfs_type_t;

/* File stat structure */
typedef struct {
    uint64_t inode;
    uint32_t mode;        /* Type + permissions */
    uint32_t uid;
    uint32_t gid;
    uint64_t size;
    uint64_t atime;       /* Access time */
    uint64_t mtime;       /* Modification time */
    uint64_t ctime;       /* Change time */
    uint32_t nlink;       /* Number of links */
} vfs_stat_t;

/* Directory entry */
typedef struct {
    uint64_t inode;
    uint32_t type;
    char name[256];
} vfs_dirent_t;

/* Filesystem operations */
typedef struct {
    int (*mount)(const char* device);
    int (*unmount)(void);
    int (*open)(const char* path);
    int (*close)(int fd);
    int (*read)(int fd, void* buffer, uint32_t size);
    int (*write)(int fd, const void* buffer, uint32_t size);
    int (*stat)(const char* path, vfs_stat_t* stat);
    int (*readdir)(const char* path);
    int (*mkdir)(const char* path, uint32_t mode);
    int (*rmdir)(const char* path);
    int (*unlink)(const char* path);
} vfs_ops_t;

/* Filesystem type */
typedef struct {
    const char* name;
    vfs_ops_t* ops;
} vfs_filesystem_t;

/* Initialize VFS */
void vfs_init(void);

/* Register filesystem */
int vfs_register(const char* name, vfs_ops_t* ops);

/* Mount filesystem */
int vfs_mount(const char* path, const char* fstype, const char* device);

/* Open file */
int vfs_open(const char* path);
/* Open a file with syscall access-mode semantics (0=read, 1=write, 2=read/write). */
int vfs_open_mode(const char* path, int access_mode);

/* Close file */
int vfs_close(int fd);

/* Read file */
int vfs_read(int fd, void* buffer, uint32_t size);

/* Write file */
int vfs_write(int fd, const void* buffer, uint32_t size);

/* Get file stats */
int vfs_stat(const char* path, vfs_stat_t* stat);

/* Remove a file */
int vfs_unlink(const char* path);

/* Read directory entries */
int vfs_readdir(const char* path);
int vfs_readdir_entries(const char* path, vfs_dirent_t* entries,
                        uint32_t capacity);

/* Create an empty file */
int vfs_create(const char* path, uint32_t mode);

/* Truncate or extend a file to `size` bytes (btrfs data path) */
int vfs_truncate(const char* path, uint64_t size);

/* Create directory */
int vfs_mkdir(const char* path, uint32_t mode);

/* Remove directory */
int vfs_rmdir(const char* path);

/* Rename a file or directory */
int vfs_rename(const char* oldpath, const char* newpath);
int vfs_chmod(const char* path, uint32_t permissions);

/* Create empty memfs file/dir (helper) */
int vfs_create_mem(const char* path, int is_dir, uint32_t mode);

/* Create a memfs file with initial contents (used for /bin at boot) */
int vfs_create_mem_blob(const char* path, const void* data, uint32_t size, uint32_t mode);

/* True when path belongs to the in-memory /mem or /bin filesystem */
int vfs_is_memfs_path(const char* path);

/* Register memfs under VFS and mount at /mem */
int memfs_register_vfs(void);

/* musl port helpers: seek/stat/dup by fd */
int64_t vfs_lseek(int fd, int64_t offset, int whence);
int vfs_fstat(int fd, vfs_stat_t* stat);
int vfs_dup(int oldfd);
int vfs_dup2(int oldfd, int newfd);
int vfs_fsync(int fd);

/* File-backed mmap helpers: copy the open descriptor's path and perform
 * position-independent reads/writes without disturbing the shared offset. */
int vfs_fd_path(int fd, char* out, uint32_t capacity);
int vfs_pread(int fd, void* buffer, uint32_t size, uint64_t offset);
int vfs_pwrite(int fd, const void* buffer, uint32_t size, uint64_t offset);
int vfs_fd_is_writable(int fd);
int vfs_fd_is_readable(int fd);

#endif
