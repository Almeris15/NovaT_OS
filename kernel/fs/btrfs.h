#ifndef _BTRFS_H
#define _BTRFS_H

#include <stdint.h>

/* Btrfs Constants */
#define BTRFS_MAGIC 0x4D5F4253  /* "_BHRfS_" in little-endian: 0x5346544D */
#define BTRFS_SECTOR_SIZE 4096
#define BTRFS_MAX_FILESYSTEMS 1
#define BTRFS_MAX_OPEN_FILES 32

/* Object types */
typedef enum {
    BTRFS_INODE_ITEM = 1,
    BTRFS_INODE_REF = 12,
    BTRFS_INODE_EXTREF = 13,
    BTRFS_DIR_ITEM = 84,
    BTRFS_DIR_INDEX = 96,
    BTRFS_EXTENT_DATA = 108,
    BTRFS_EXTENT_CSUM = 128,
    BTRFS_ROOT_ITEM = 132,
    BTRFS_ROOT_REF = 156,
    BTRFS_EXTENT_ITEM = 168,
    BTRFS_TREE_BLOCK_REF = 176,
    BTRFS_EXTENT_DATA_REF = 178,
    BTRFS_EXTENT_REF_V0 = 180,
    BTRFS_SHARED_BLOCK_REF = 182,
    BTRFS_SHARED_DATA_REF = 184,
    BTRFS_BLOCK_GROUP_ITEM = 192,
    BTRFS_FREE_SPACE_INFO = 198,
    BTRFS_FREE_SPACE_EXTENT = 199,
    BTRFS_FREE_SPACE_BITMAP = 200,
    BTRFS_DEV_EXTENT = 204,
    BTRFS_DEV_ITEM = 216,
    BTRFS_CHUNK_ITEM = 228,
} btrfs_item_type_t;

/* Key structure (same for all items) */
typedef struct {
    uint64_t objectid;     /* Object ID (inode number for inodes) */
    uint8_t  type;         /* Item type */
    uint64_t offset;       /* Offset or additional data */
} __attribute__((packed)) btrfs_key_t;

/* Superblock (sector 0) */
typedef struct {
    uint8_t  checksum[32];        /* BLAKE2B checksum */
    uint8_t  fsid[16];            /* Filesystem ID */
    uint64_t bytenr;              /* Physical address of this block */
    uint64_t flags;               /* Flags */
    uint8_t  magic[8];            /* Magic number */
    uint64_t generation;          /* Generation number */
    uint64_t root;                /* Root tree bytenr */
    uint64_t chunk_root;          /* Chunk tree bytenr */
    uint64_t log_root;            /* Log tree bytenr */
    uint64_t log_root_transid;    /* Log root transaction ID */
    uint64_t total_bytes;         /* Total filesystem bytes */
    uint64_t bytes_used;          /* Bytes currently used */
    uint64_t root_dir_objectid;   /* Root directory inode */
    uint64_t num_devices;         /* Number of devices */
    uint32_t sectorsize;          /* Sector size */
    uint32_t nodesize;            /* Node/block size */
    uint32_t leafsize;            /* Leaf size (same as nodesize) */
    uint32_t stripesize;          /* Stripe size */
    uint32_t sys_chunk_array_size; /* System chunk array size */
    uint64_t chunk_root_generation;
    uint64_t compat_flags;        /* Compatible features */
    uint64_t compat_ro_flags;     /* Compatible read-only features */
    uint64_t incompat_flags;      /* Incompatible features */
    uint16_t csum_type;           /* Checksum type */
    uint8_t  root_level;          /* Root tree level */
    uint8_t  chunk_root_level;    /* Chunk tree level */
    uint8_t  log_root_level;      /* Log tree level */
    uint8_t  reserved[256 - 160]; /* Reserved space */
} __attribute__((packed)) btrfs_superblock_t;

/* Inode item structure (simplified) */
typedef struct {
    uint64_t generation;      /* Transaction ID when created */
    uint64_t transid;         /* Transaction ID when last modified */
    uint64_t size;            /* File size in bytes */
    uint64_t nbytes;          /* Number of bytes (with COW) */
    uint64_t block_group;     /* Block group */
    uint32_t nlink;           /* Number of links */
    uint32_t uid;             /* User ID */
    uint32_t gid;             /* Group ID */
    uint32_t mode;            /* File mode (permissions + type) */
    uint64_t rdev;            /* Device ID (if special file) */
    uint64_t flags;           /* Inode flags */
    uint64_t sequence;        /* Sequence number */
} __attribute__((packed)) btrfs_inode_item_t;

/* Directory item (simplified) */
typedef struct {
    uint64_t location;        /* Referenced item's inode (simplified) */
    uint64_t transid;         /* Transaction ID */
    uint16_t data_len;        /* Data length */
    uint16_t name_len;        /* Name length */
    uint8_t  type;            /* Item type (file/dir/etc) */
    char     name[];          /* Filename (variable length) */
} __attribute__((packed)) btrfs_dir_item_t;

/* Extent data item header (simplified) */
typedef struct {
    uint64_t generation;      /* Generation */
    uint64_t ram_bytes;       /* RAM bytes */
    uint8_t  compression;     /* Compression type */
    uint8_t  encryption;      /* Encryption type */
    uint16_t other_encoding;  /* Other encoding */
    uint8_t  type;            /* 0 inline, 1 regular extent (simplified) */
    /* For regular extents: physical layout follows */
} __attribute__((packed)) btrfs_extent_data_t;

/* Simplified regular file extent payload (following btrfs_extent_data_t) */
typedef struct {
    uint8_t  type;            /* 1 = regular, 0 = inline (redundant but handy) */
    uint8_t  reserved[7];
    uint64_t disk_bytenr;     /* physical disk address in bytes */
    uint64_t disk_num_bytes;  /* bytes on disk */
    uint64_t offset;          /* logical offset within file */
    uint64_t num_bytes;       /* logical length */
} __attribute__((packed)) btrfs_file_extent_t;

/* Filesystem instance */
typedef struct {
    btrfs_superblock_t sb;    /* Superblock */
    uint8_t* root_node;       /* Root tree node cache */
    uint64_t root_lba;        /* Root tree bytenr (bytes) */
    const char* device;       /* Block device name (e.g., "ata0") */
} btrfs_fs_t;

extern btrfs_fs_t btrfs_fs;

/* File handle */
typedef struct {
    uint64_t inode_num;       /* Inode number */
    uint64_t position;        /* Current read position */
    uint64_t size;            /* File size */
    int in_use;               /* Whether this FD is open */
} btrfs_file_t;

/* Open file table */
extern btrfs_file_t open_files[BTRFS_MAX_OPEN_FILES];

/* Initialize btrfs filesystem */
void btrfs_init(void);

/* Mount filesystem from disk */
int btrfs_mount(const char* device);

/* Read inode from disk */
int btrfs_read_inode(uint64_t inode_num, btrfs_inode_item_t* inode);

/* Open file by path */
int btrfs_open(const char* path);

/* Read from file */
int btrfs_read(int fd, void* buffer, uint32_t size);

/* Write to file */
int btrfs_write(int fd, const void* buffer, uint32_t size);

/* Seek to file offset */
int btrfs_seek(int fd, uint64_t offset);

/* Get file info */
int btrfs_stat(const char* path, btrfs_inode_item_t* stat);

/* List directory */
int btrfs_readdir(const char* path);

/* Create directory */
int btrfs_mkdir(const char* path, uint32_t mode);

/* Remove directory */
int btrfs_rmdir(const char* path);

/* Remove file */
int btrfs_unlink(const char* path);

/* Exported helpers */
btrfs_fs_t* btrfs_get_fs(void);
int btrfs_resolve_path(const char* path, uint64_t* inode_out);

/* Close file descriptor */
void btrfs_close_file(int fd);

/* Write dirty nodes to disk (for Phase 1 - no-op, keeps in memory) */
int btrfs_sync(void);

#endif