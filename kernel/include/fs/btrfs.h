#ifndef _BTRFS_H
#define _BTRFS_H

#include <stdint.h>

/* Btrfs on-disk constants. The structures below follow the published on-disk
 * format (btrfs-dev-docs trees.txt); they are not "simplified" variants. The
 * read path supports a single-device, single-profile filesystem with
 * BLAKE2b-256 checksums and no compression. */

#define BTRFS_MAGIC "_BHRfS_M"
#define BTRFS_MAGIC_LEN 8

#define BTRFS_SUPER_INFO_OFFSET 0x10000ULL   /* first superblock copy */
#define BTRFS_SUPER_INFO_SIZE 4096
#define BTRFS_CSUM_SIZE 32
#define BTRFS_FSID_SIZE 16
#define BTRFS_LABEL_SIZE 256
#define BTRFS_SYSTEM_CHUNK_ARRAY_SIZE 2048
/* Offset of sys_chunk_array in the superblock. */
#define BTRFS_SYS_CHUNK_ARRAY_OFFSET 0x32B
/* Offset of the label field. */
#define BTRFS_SUPER_LABEL_OFFSET 0x12B

#define BTRFS_SECTOR_SIZE 4096
#define BTRFS_NODE_SIZE 4096
#define BTRFS_HEADER_SIZE 101
#define BTRFS_MAX_LEVEL 8
#define BTRFS_MAX_FILESYSTEMS 1
#define BTRFS_MAX_OPEN_FILES 32
#define BTRFS_MAX_CHUNK_MAPS 16

/* Checksum types (superblock csum_type). Only BLAKE2b-256 is implemented. */
#define BTRFS_CSUM_TYPE_CRC32C 0
#define BTRFS_CSUM_TYPE_XXHASH 1
#define BTRFS_CSUM_TYPE_SHA256 2
#define BTRFS_CSUM_TYPE_BLAKE2 3

/* Tree object ids */
#define BTRFS_ROOT_TREE_OBJECTID 1ULL
#define BTRFS_EXTENT_TREE_OBJECTID 2ULL
#define BTRFS_CHUNK_TREE_OBJECTID 3ULL
#define BTRFS_FS_TREE_OBJECTID 5ULL
#define BTRFS_CSUM_TREE_OBJECTID 7ULL
#define BTRFS_FIRST_CHUNK_TREE_OBJECTID 256ULL
#define BTRFS_FIRST_FREE_OBJECTID 256ULL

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
    BTRFS_METADATA_ITEM = 169,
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

/* Directory entry file types stored in btrfs_dir_item.type. */
#define BTRFS_FT_UNKNOWN   0
#define BTRFS_FT_REG_FILE  1
#define BTRFS_FT_DIR       2
#define BTRFS_FT_SYMLINK   7

/* Block group/profile flags. */
#define BTRFS_BLOCK_GROUP_DATA     (1ULL << 0)
#define BTRFS_BLOCK_GROUP_SYSTEM   (1ULL << 1)
#define BTRFS_BLOCK_GROUP_METADATA (1ULL << 2)

/* Extent item flags. */
#define BTRFS_EXTENT_FLAG_DATA       (1ULL << 0)
#define BTRFS_EXTENT_FLAG_TREE_BLOCK (1ULL << 1)
#define BTRFS_BLOCK_GROUP_RAID0    (1ULL << 3)
#define BTRFS_BLOCK_GROUP_RAID1    (1ULL << 4)
#define BTRFS_BLOCK_GROUP_DUP      (1ULL << 5)
#define BTRFS_BLOCK_GROUP_RAID10   (1ULL << 6)
#define BTRFS_BLOCK_GROUP_RAID5    (1ULL << 7)
#define BTRFS_BLOCK_GROUP_RAID6    (1ULL << 8)
#define BTRFS_BLOCK_GROUP_RAID1C3  (1ULL << 9)
#define BTRFS_BLOCK_GROUP_RAID1C4  (1ULL << 10)
#define BTRFS_BLOCK_GROUP_PROFILE_MASK \
    (BTRFS_BLOCK_GROUP_RAID0 | BTRFS_BLOCK_GROUP_RAID1 | \
     BTRFS_BLOCK_GROUP_DUP | BTRFS_BLOCK_GROUP_RAID10 | \
     BTRFS_BLOCK_GROUP_RAID5 | BTRFS_BLOCK_GROUP_RAID6 | \
     BTRFS_BLOCK_GROUP_RAID1C3 | BTRFS_BLOCK_GROUP_RAID1C4)

/* Incompatible feature bits. */
#define BTRFS_FEATURE_INCOMPAT_MIXED_BACKREF    (1ULL << 0)
#define BTRFS_FEATURE_INCOMPAT_DEFAULT_SUBVOL   (1ULL << 1)
#define BTRFS_FEATURE_INCOMPAT_MIXED_GROUPS     (1ULL << 2)
#define BTRFS_FEATURE_INCOMPAT_COMPRESS_LZO     (1ULL << 3)
#define BTRFS_FEATURE_INCOMPAT_COMPRESS_ZSTD    (1ULL << 4)
#define BTRFS_FEATURE_INCOMPAT_BIG_METADATA     (1ULL << 5)
#define BTRFS_FEATURE_INCOMPAT_EXTENDED_IREF    (1ULL << 6)
#define BTRFS_FEATURE_INCOMPAT_RAID56           (1ULL << 7)
#define BTRFS_FEATURE_INCOMPAT_SKINNY_METADATA  (1ULL << 8)
#define BTRFS_FEATURE_INCOMPAT_NO_HOLES         (1ULL << 9)
#define BTRFS_FEATURE_INCOMPAT_METADATA_UUID    (1ULL << 10)
#define BTRFS_FEATURE_INCOMPAT_RAID1C34         (1ULL << 11)
#define BTRFS_FEATURE_INCOMPAT_ZONED            (1ULL << 12)

#define BTRFS_FEATURE_COMPAT_RO_FREE_SPACE_TREE (1ULL << 0)
#define BTRFS_FEATURE_COMPAT_RO_FREE_SPACE_TREE_VALID (1ULL << 1)
#define BTRFS_FEATURE_COMPAT_RO_BLOCK_GROUP_TREE (1ULL << 3)
#define BTRFS_SUPPORTED_COMPAT 0ULL
#define BTRFS_SUPPORTED_COMPAT_RO \
    (BTRFS_FEATURE_COMPAT_RO_FREE_SPACE_TREE | \
     BTRFS_FEATURE_COMPAT_RO_FREE_SPACE_TREE_VALID)

/* Features this read-only implementation understands. Everything else is
 * rejected at mount time instead of being silently misread. */
#define BTRFS_SUPPORTED_INCOMPAT \
    (BTRFS_FEATURE_INCOMPAT_MIXED_BACKREF | \
     BTRFS_FEATURE_INCOMPAT_MIXED_GROUPS | \
     BTRFS_FEATURE_INCOMPAT_EXTENDED_IREF | \
     BTRFS_FEATURE_INCOMPAT_SKINNY_METADATA | \
     BTRFS_FEATURE_INCOMPAT_NO_HOLES)

/* File extent types. */
#define BTRFS_FILE_EXTENT_INLINE    0
#define BTRFS_FILE_EXTENT_REG       1
#define BTRFS_FILE_EXTENT_PREALLOC  2

/* Key structure (17 bytes on disk, packed). */
typedef struct {
    uint64_t objectid;     /* Object ID (inode number for inodes) */
    uint8_t  type;         /* Item type */
    uint64_t offset;       /* Offset or additional data */
} __attribute__((packed)) btrfs_key_t;

/* Superblock prefix (fields used by the read path). The on-disk superblock is
 * 4096 bytes; this structure covers through the label field. */
typedef struct {
    uint8_t  checksum[32];        /* BLAKE2b-256 over bytes 32..4095 */
    uint8_t  fsid[16];            /* Filesystem ID */
    uint64_t bytenr;              /* Physical address of this block (0x10000) */
    uint64_t flags;               /* Filesystem flags */
    uint8_t  magic[8];            /* "_BHRfS_M" */
    uint64_t generation;          /* Generation number */
    uint64_t root;                /* Root tree logical bytenr */
    uint64_t chunk_root;          /* Chunk tree logical bytenr */
    uint64_t log_root;            /* Log tree logical bytenr */
    uint64_t log_root_transid;    /* Log root transaction ID */
    uint64_t total_bytes;         /* Total filesystem bytes */
    uint64_t bytes_used;          /* Bytes currently used */
    uint64_t root_dir_objectid;   /* Root directory inode (256) */
    uint64_t num_devices;         /* Number of devices */
    uint32_t sectorsize;          /* Sector size */
    uint32_t nodesize;            /* Node/block size */
    uint32_t leafsize;            /* Leaf size (same as nodesize) */
    uint32_t stripesize;          /* Stripe size */
    uint32_t sys_chunk_array_size;/* System chunk array size */
    uint64_t chunk_root_generation;
    uint64_t compat_flags;        /* Compatible features */
    uint64_t compat_ro_flags;     /* Compatible read-only features */
    uint64_t incompat_flags;      /* Incompatible features */
    uint16_t csum_type;           /* Checksum type */
    uint8_t  root_level;          /* Root tree level */
    uint8_t  chunk_root_level;    /* Chunk tree level */
    uint8_t  log_root_level;      /* Log tree level */
    uint8_t  dev_item[98];        /* struct btrfs_dev_item */
    char     label[BTRFS_LABEL_SIZE];
} __attribute__((packed)) btrfs_superblock_t;

/* Inode item prefix (the on-disk item is 160 bytes; the read path only needs
 * the fields through `sequence`, which share the on-disk offsets). */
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

/* Directory item: on-disk location is a full 17-byte disk key. */
typedef struct {
    btrfs_key_t location;     /* Referenced item key (objectid = inode) */
    uint64_t transid;         /* Transaction ID */
    uint16_t data_len;        /* Extra data length */
    uint16_t name_len;        /* Name length */
    uint8_t  type;            /* BTRFS_FT_* */
} __attribute__((packed)) btrfs_dir_item_t;

/* File extent item (53 bytes). Inline data follows the item when
 * compression == 0 && type == BTRFS_FILE_EXTENT_INLINE. */
typedef struct {
    uint64_t generation;
    uint64_t ram_bytes;       /* Uncompressed size of the extent */
    uint8_t  compression;     /* 0 = none; compressed extents are rejected */
    uint8_t  encryption;      /* Must be 0 */
    uint16_t other_encoding;
    uint8_t  type;            /* BTRFS_FILE_EXTENT_* */
    uint64_t disk_bytenr;     /* Logical address of the extent */
    uint64_t disk_num_bytes;  /* Bytes allocated on disk */
    uint64_t offset;          /* Offset inside the extent */
    uint64_t num_bytes;       /* Logical bytes covered */
} __attribute__((packed)) btrfs_extent_data_t;

/* Root item (fields through `level`; offsets match the on-disk layout). */
typedef struct {
    uint8_t  inode[160];      /* struct btrfs_inode_item */
    uint64_t generation;
    uint64_t root_dirid;
    uint64_t bytenr;          /* Logical address of the tree root */
    uint64_t byte_limit;
    uint64_t bytes_used;
    uint64_t last_snapshot;
    uint64_t flags;
    uint32_t refs;
    btrfs_key_t drop_progress;
    uint8_t  drop_level;
    uint8_t  level;           /* Tree root level */
} __attribute__((packed)) btrfs_root_item_t;

/* Chunk item (48 bytes) followed by num_stripes stripes. */
typedef struct {
    uint64_t length;
    uint64_t owner;
    uint64_t stripe_len;
    uint64_t type;
    uint32_t io_align;
    uint32_t io_width;
    uint32_t sector_size;
    uint16_t num_stripes;
    uint16_t sub_stripes;
} __attribute__((packed)) btrfs_chunk_t;

/* Extent-item prefix (24 bytes). Inline refs follow it. */
typedef struct {
    uint64_t refs;
    uint64_t generation;
    uint64_t flags;
} __attribute__((packed)) btrfs_extent_item_t;

/* Inline ref header: TREE_BLOCK_REF (offset = owner) or EXTENT_DATA_REF
 * (offset = ref hash, followed by btrfs_extent_data_ref_t). */
typedef struct {
    uint8_t  type;
    uint64_t offset;
} __attribute__((packed)) btrfs_extent_inline_ref_t;

typedef struct {
    uint64_t root;
    uint64_t objectid;
    uint64_t offset;
    uint32_t count;
} __attribute__((packed)) btrfs_extent_data_ref_t;

typedef struct {
    uint64_t used;
    uint64_t chunk_objectid;
    uint64_t flags;
} __attribute__((packed)) btrfs_block_group_item_t;

typedef struct {
    uint64_t devid;
    uint64_t offset;         /* Physical offset of this stripe */
    uint8_t  dev_uuid[16];
} __attribute__((packed)) btrfs_stripe_t;

/* Logical -> physical chunk mapping kept for the mounted filesystem. */
typedef struct {
    uint64_t logical;        /* First logical byte covered */
    uint64_t length;         /* Chunk length in bytes */
    uint64_t physical;       /* Physical offset of the single stripe */
    uint64_t type;           /* Block group flags */
    uint64_t owner;
    int      used;
} btrfs_chunk_map_t;

/* Filesystem instance */
typedef struct {
    btrfs_superblock_t sb;    /* Superblock */
    uint8_t* root_node;       /* Root tree node cache */
    uint64_t root_lba;        /* Root tree logical bytenr (bytes) */
    const char* device;       /* Block device name (e.g., "ata0") */

    /* Mounted-tree state. */
    int      mounted;
    int      writable;        /* writable mount: S2 metadata + S3 data writes allowed */
    uint8_t  chunk_uuid[16];  /* copied from the chunk tree root header */
    char     mount_path[64];  /* VFS prefix, e.g. "/disk" */
    char     label[64];
    uint64_t fs_root;         /* FS tree logical root */
    uint8_t  fs_root_level;
    uint64_t csum_root;       /* Checksum tree logical root */
    uint8_t  csum_root_level;
    uint64_t extent_root;     /* Extent tree logical root (0 = absent) */
    uint8_t  extent_root_level;
    uint64_t root_dirid;      /* Root directory inode */
    uint64_t generation;
    uint8_t  sys_chunk_array[BTRFS_SYSTEM_CHUNK_ARRAY_SIZE];
    uint32_t sys_chunk_array_size;
    btrfs_chunk_map_t chunks[BTRFS_MAX_CHUNK_MAPS];
    int      chunk_count;
} btrfs_fs_t;

extern btrfs_fs_t btrfs_fs;

/* File handle */
typedef struct {
    uint64_t inode_num;       /* Inode number */
    uint64_t position;        /* Current read position */
    uint64_t size;            /* File size */
    int in_use;               /* Whether this FD is open */
    int refs;                 /* Descriptor references (open/dup/dup2) */
} btrfs_file_t;

/* Open file table */
extern btrfs_file_t open_files[BTRFS_MAX_OPEN_FILES];

/* Initialize btrfs filesystem */
void btrfs_init(void);

/* Mount the filesystem read-only from a block device. The VFS prefix must be
 * set with btrfs_set_mount_path() before paths are resolved. */
int btrfs_mount(const char* device);

/* Mount read-write. In addition to the read-only validation this requires the
 * NovaT allocator state block written by the mutable fixture; standard images
 * remain read-only. */
int btrfs_mount_rw(const char* device);
void btrfs_set_mount_path(const char* path);
int btrfs_is_mounted(void);

/* Read inode from disk */
int btrfs_read_inode(uint64_t inode_num, btrfs_inode_item_t* inode);

/* Open file by path */
int btrfs_open(const char* path);

/* Read from file */
int btrfs_read(int fd, void* buffer, uint32_t size);

/* Write to file. S3 rewrites the file's data blocks, checksums and metadata
 * through the redo journal before returning. */
int btrfs_write(int fd, const void* buffer, uint32_t size);

/* Truncate or extend a file to `size` bytes (S3 data path). */
int btrfs_truncate(const char* path, uint64_t size);

/* Seek to file offset */
int btrfs_seek(int fd, uint64_t offset);

/* Get file info */
int btrfs_stat(const char* path, btrfs_inode_item_t* stat);

/* List directory */
int btrfs_readdir(const char* path);
int btrfs_readdir_entries(const char* path, void* entries,
                          uint32_t capacity, uint32_t entry_size);

/* Create a file (S2: metadata persisted through the redo journal) */
int btrfs_create(const char* path, uint32_t mode);

/* Create directory (S2: metadata persisted through the redo journal) */
int btrfs_mkdir(const char* path, uint32_t mode);

/* Remove directory (S2: metadata persisted through the redo journal) */
int btrfs_rmdir(const char* path);

/* Remove file (S2: metadata and data extents freed, persisted) */
int btrfs_unlink(const char* path);

/* Rename a file or directory within the mounted filesystem (S2). */
int btrfs_rename(const char* old_path, const char* new_path);
/* Change permission metadata on a writable mounted volume. This does not
 * implement access control; NovaT remains a trusted-console single-user model. */
int btrfs_chmod(const char* path, uint32_t permissions);

/* Exported helpers */
btrfs_fs_t* btrfs_get_fs(void);
int btrfs_resolve_path(const char* path, uint64_t* inode_out);

/* Close file descriptor */
void btrfs_close_file(int fd);
/* Take another reference to an open file descriptor (dup/dup2). */
int btrfs_dup_file(int fd);

/* Flush pending writes. Every write commits synchronously, so this is a
 * durability barrier with nothing left to do (S3). */
int btrfs_sync(void);

/* Map a logical filesystem address to a physical byte offset. */
int btrfs_map_logical(uint64_t logical, uint64_t* physical);

#endif
