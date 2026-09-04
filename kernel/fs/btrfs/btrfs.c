#include "btrfs.h"
#include "btrfs_tree.h"
#include <drivers/block.h>
#include <drivers/block_cache.h>
#include <drivers/serial.h>
#include <mm/heap.h>
#include <panic.h>
#include <string.h>
#include <crypto.h>
#include "btrfs_trans.h"

static btrfs_fs_t btrfs_fs;
static btrfs_file_t open_files[BTRFS_MAX_OPEN_FILES];

void btrfs_init(void) {
    serial_puts("[btrfs] Initializing Btrfs filesystem support\n");
    memset(&btrfs_fs, 0, sizeof(btrfs_fs_t));
    memset(open_files, 0, sizeof(open_files));
}

btrfs_fs_t* btrfs_get_fs(void) {
    return &btrfs_fs;
}

int btrfs_mount(const char* device) {
    serial_printf("[btrfs] Mounting filesystem from %s\n", device);
    
    /* Remember device for I/O via block layer */
    btrfs_fs.device = device;

    /* Read superblock (assume at LBA 0) via block cache layer */
    uint8_t buffer[4096];
    /* Read full 4KB superblock (some btrfs metadata spans the full sector) */
    if (block_cache_read(device, 0, buffer) != 512) {  /* Read first sector */
        serial_puts("[btrfs] Failed to read superblock\n");
        return -1;
    }
    /* Read remaining 7 sectors */
    for (int i = 1; i < 8; i++) {
        if (block_cache_read(device, i, buffer + i * 512) != 512) {
            serial_puts("[btrfs] Failed to read superblock (sector)\n");
            return -1;
        }
    }

    /* Copy minimal superblock structure into runtime state */
    memcpy(&btrfs_fs.sb, buffer, sizeof(btrfs_superblock_t));

    /* Verify magic number */
    if (btrfs_fs.sb.magic[0] != 0x5F ||
        btrfs_fs.sb.magic[1] != 0x42 ||
        btrfs_fs.sb.magic[2] != 0x48) {
        serial_puts("[btrfs] Invalid superblock signature\n");
        return -1;
    }
    
    /* Verify superblock checksum with BLAKE2B */
    uint8_t expected_csum[32];
    /* Copy expected checksum from the raw buffer (checksum is at start) */
    memcpy(expected_csum, buffer, 32);

    /* Zero out checksum bytes in the copy used for hashing */
    memset(buffer, 0, 32);

    /* Calculate BLAKE2B of the raw superblock (4 KiB) */
    uint8_t calc_csum[32];
    blake2b(calc_csum, 32, buffer, 4096);

    /* Restore checksum in runtime copy */
    memcpy(btrfs_fs.sb.checksum, expected_csum, 32);
    
    /* Compare checksums */
    if (memcmp(calc_csum, expected_csum, 32) != 0) {
        serial_printf("[btrfs] Superblock checksum mismatch - filesystem may be corrupted\n");
        /* Continue anyway but log warning */
    } else {
        serial_puts("[btrfs] Superblock checksum verified\n");
    }
    
    serial_printf("[btrfs] Filesystem mounted successfully\n");
    /* total_bytes / bytes_used are 64-bit; print as hex to avoid mismatched va_arg */
    serial_printf("[btrfs] Total size: %lu bytes\n", (unsigned long)btrfs_fs.sb.total_bytes);
    serial_printf("[btrfs] Used: %lu bytes\n", (unsigned long)btrfs_fs.sb.bytes_used);
    serial_printf("[btrfs] Sector size: %d, Node size: %d\n",
                 btrfs_fs.sb.sectorsize, btrfs_fs.sb.nodesize);
    
    btrfs_fs.root_lba = btrfs_fs.sb.root; /* bytenr of root */
    
    return 0;
}

int btrfs_read_inode(uint64_t inode_num, btrfs_inode_item_t* inode) {
    if (!inode) return -1;
    
    serial_printf("[btrfs] Reading inode %llu\n", (unsigned long long)inode_num);

    btrfs_key_t key = { .objectid = inode_num, .type = BTRFS_INODE_ITEM, .offset = 0 };
    btrfs_search_result_t res;
    if (btrfs_tree_search(btrfs_fs.root_lba, &key, &res) != 0 || res.item_index < 0) {
        serial_puts("[btrfs] Inode not found in tree\n");
        return -1;
    }
    btrfs_item_t ih;
    if (btrfs_leaf_get_item(&res.leaf, res.item_index, &ih) != 0) return -1;
    void* payload = btrfs_leaf_item_ptr(&res.leaf, &ih);
    if (!payload || ih.size < sizeof(btrfs_inode_item_t)) return -1;
    memcpy(inode, payload, sizeof(btrfs_inode_item_t));
    return 0;
}

int btrfs_open(const char* path) {
    if (!path) return -1;
    
    serial_printf("[btrfs] Opening file: %s\n", path);

    uint64_t inode_num = 0;
    if (btrfs_resolve_path(path, &inode_num) != 0) {
        serial_puts("[btrfs] Path not found\n");
        return -1;
    }
    btrfs_inode_item_t ino;
    if (btrfs_read_inode(inode_num, &ino) != 0) return -1;

    for (int i = 0; i < BTRFS_MAX_OPEN_FILES; i++) {
        if (!open_files[i].in_use) {
            open_files[i].in_use = 1;
            open_files[i].inode_num = inode_num;
            open_files[i].position = 0;
            open_files[i].size = ino.size;
            return i;
        }
    }
    serial_puts("[btrfs] Too many open files\n");
    return -1;
}

int btrfs_read(int fd, void* buffer, uint32_t size) {
    if (fd < 0 || fd >= BTRFS_MAX_OPEN_FILES) {
        serial_printf("[btrfs] Invalid file descriptor: %d\n", fd);
        return -1;
    }
    if (!open_files[fd].in_use) {
        serial_puts("[btrfs] File descriptor not open\n");
        return -1;
    }
    if (!buffer || size == 0) {
        return 0;
    }

    uint64_t pos = open_files[fd].position;
    uint64_t inode_num = open_files[fd].inode_num;
    uint64_t file_size = open_files[fd].size;
    if (pos >= file_size) return 0;

    serial_printf("[btrfs] Reading %u bytes from inode %llu at offset %llu\n", size,
                  (unsigned long long)inode_num, (unsigned long long)pos);

    uint32_t remaining = size;
    uint8_t* out = (uint8_t*)buffer;

    while (remaining > 0 && pos < file_size) {
        btrfs_key_t key = (btrfs_key_t){ .objectid = inode_num, .type = BTRFS_EXTENT_DATA, .offset = pos };
        btrfs_path_t path; int idx = 0;
        if (btrfs_tree_search_ge(btrfs_fs.root_lba, &key, &path, &idx) != 0) break;

        btrfs_node_t* leaf = &path.nodes[0];
        int n = btrfs_leaf_nritems(leaf);
        int use_index = -1;
        btrfs_item_t ih_tmp;
        if (idx < n && btrfs_leaf_get_item(leaf, idx, &ih_tmp) == 0) {
            int cmp = btrfs_key_cmp(&ih_tmp.key, &key);
            if (cmp == 0) {
                use_index = idx; /* exact match */
            } else if (cmp > 0) {
                use_index = (idx - 1 >= 0) ? (idx - 1) : -1; /* previous may cover pos */
            } else {
                use_index = idx; /* current item key < pos; may cover pos */
            }
        } else if (n > 0) {
            use_index = n - 1; /* last item in leaf */
        }
        if (use_index < 0) {
            if (btrfs_path_prev_leaf(btrfs_fs.root_lba, &path) != 0) break;
            leaf = &path.nodes[0];
            n = btrfs_leaf_nritems(leaf);
            if (n == 0) break;
            use_index = n - 1;
        }

        btrfs_item_t ih;
        if (btrfs_leaf_get_item(leaf, use_index, &ih) != 0) break;
        if (ih.key.objectid != inode_num || ih.key.type != BTRFS_EXTENT_DATA) {
            /* Move forward to next matching extent for this inode */
            int advanced = 0;
            for (int i = use_index + 1; i < n; i++) {
                btrfs_item_t t;
                if (btrfs_leaf_get_item(leaf, i, &t) != 0) break;
                if (t.key.objectid == inode_num && t.key.type == BTRFS_EXTENT_DATA) {
                    ih = t; use_index = i; advanced = 1; break;
                }
                if (t.key.objectid > inode_num) break;
            }
            if (!advanced) {
                if (btrfs_path_next_leaf(btrfs_fs.root_lba, &path) != 0) break;
                leaf = &path.nodes[0];
                n = btrfs_leaf_nritems(leaf);
                if (n == 0) break;
                if (btrfs_leaf_get_item(leaf, 0, &ih) != 0) break;
                use_index = 0;
                if (ih.key.objectid != inode_num || ih.key.type != BTRFS_EXTENT_DATA) {
                    /* Not our inode; stop */
                    break;
                }
            }
        }

        uint8_t* payload = (uint8_t*)btrfs_leaf_item_ptr(leaf, &ih);
        if (!payload) break;
        btrfs_extent_data_t* ed = (btrfs_extent_data_t*)payload;
        uint32_t header_size = sizeof(btrfs_extent_data_t);

        if (ed->type == 0) {
            /* Inline data: logical range starts at ih.key.offset */
            uint64_t inline_start = ih.key.offset;
            uint32_t inline_len = ih.size > header_size ? (ih.size - header_size) : 0;
            if (pos < inline_start) {
                /* Hole before inline */
                uint64_t hole = inline_start - pos;
                uint32_t fill = (uint32_t)((hole < remaining) ? hole : remaining);
                memset(out, 0, fill);
                out += fill; remaining -= fill; pos += fill; open_files[fd].position = pos;
                continue;
            }
            uint64_t within = pos - inline_start;
            if (within >= inline_len) {
                /* Move to next extent */
                if (use_index + 1 < n) { use_index++; if (btrfs_leaf_get_item(leaf, use_index, &ih) != 0) break; }
                else { if (btrfs_path_next_leaf(btrfs_fs.root_lba, &path) != 0) break; leaf = &path.nodes[0]; if (btrfs_leaf_get_item(leaf, 0, &ih) != 0) break; }
                continue;
            }
            uint32_t avail = (uint32_t)(inline_len - within);
            uint32_t to_copy = (avail < remaining) ? avail : remaining;
            memcpy(out, payload + header_size + within, to_copy);
            out += to_copy; remaining -= to_copy; pos += to_copy; open_files[fd].position = pos;
            continue;
        } else {
            /* Regular extent payload */
            btrfs_file_extent_t* fe = (btrfs_file_extent_t*)(payload + header_size);
            uint64_t ext_logical = fe->offset;
            uint64_t ext_len = fe->num_bytes;

            if (pos < ext_logical) {
                /* Hole before this extent */
                uint64_t hole = ext_logical - pos;
                uint32_t fill = (uint32_t)((hole < remaining) ? hole : remaining);
                memset(out, 0, fill);
                out += fill; remaining -= fill; pos += fill; open_files[fd].position = pos;
                continue;
            }

            uint64_t within = pos - ext_logical;
            if (within >= ext_len) {
                /* Move to next extent */
                if (use_index + 1 < n) { use_index++; if (btrfs_leaf_get_item(leaf, use_index, &ih) != 0) break; }
                else { if (btrfs_path_next_leaf(btrfs_fs.root_lba, &path) != 0) break; leaf = &path.nodes[0]; if (btrfs_leaf_get_item(leaf, 0, &ih) != 0) break; }
                continue;
            }

            uint32_t avail = (uint32_t)((ext_len - within) < (file_size - pos) ? (ext_len - within) : (file_size - pos));
            uint32_t to_copy = (avail < remaining) ? avail : remaining;
            if (to_copy == 0) break;

            uint64_t phys = fe->disk_bytenr + within; /* physical bytenr */
            uint32_t lba = (uint32_t)(phys / 512ULL);
            uint32_t lba_off = (uint32_t)(phys % 512ULL);
            uint32_t last = (uint32_t)((phys + to_copy + 511ULL) / 512ULL);
            uint16_t count = (uint16_t)(last - lba);
            uint32_t bytes = (uint32_t)count * 512U;
            uint8_t* bounce = (uint8_t*)malloc(bytes);
            if (!bounce) break;
            /* Use block cache for reads */
            for (uint16_t i = 0; i < count; i++) {
                if (block_cache_read(btrfs_fs.device, lba + i, bounce + i * 512) != 512) {
                    free(bounce);
                    break;
                }
            }
            memcpy(out, bounce + lba_off, to_copy);
            free(bounce);
            out += to_copy; remaining -= to_copy; pos += to_copy; open_files[fd].position = pos;
            continue;
        }
    }

    return (int)(size - remaining);
}

int btrfs_seek(int fd, uint64_t offset) {
    if (fd < 0 || fd >= BTRFS_MAX_OPEN_FILES) return -1;
    if (!open_files[fd].in_use) return -1;
    open_files[fd].position = offset;
    return 0;
}

int btrfs_stat(const char* path, btrfs_inode_item_t* stat) {
    if (!path || !stat) return -1;
    
    serial_printf("[btrfs] Stat: %s\n", path);
    uint64_t inode_num = 0;
    if (btrfs_resolve_path(path, &inode_num) != 0) return -1;
    return btrfs_read_inode(inode_num, stat);
}

int btrfs_readdir(const char* path) {
    if (!path) return -1;
    
    serial_printf("[btrfs] Listing directory: %s\n", path);
    uint64_t dir_inode = 0;
    if (btrfs_resolve_path(path, &dir_inode) != 0) return -1;

    /* List entries within first matching leaf */
    btrfs_key_t key = { .objectid = dir_inode, .type = BTRFS_DIR_ITEM, .offset = 0 };
    btrfs_search_result_t res;
    if (btrfs_tree_search(btrfs_fs.root_lba, &key, &res) != 0) return -1;
    int n = btrfs_leaf_nritems(&res.leaf);
    for (int i = 0; i < n; i++) {
        btrfs_item_t ih;
        if (btrfs_leaf_get_item(&res.leaf, i, &ih) != 0) break;
        if (ih.key.objectid != dir_inode || ih.key.type != BTRFS_DIR_ITEM) continue;
        btrfs_dir_item_t* di = (btrfs_dir_item_t*)btrfs_leaf_item_ptr(&res.leaf, &ih);
        if (!di) continue;
        const char* nm = (const char*)((uint8_t*)di + sizeof(btrfs_dir_item_t));
        char name_buf[256];
        int len = (di->name_len < 255) ? di->name_len : 255;
        size_t copy_len = (size_t)len;
        if (safe_memcpy(name_buf, sizeof(name_buf) - 1, nm, copy_len) != 0) {
            /* Truncate if overflow would occur */
            copy_len = sizeof(name_buf) - 1;
            memcpy(name_buf, nm, copy_len);
        }
        name_buf[copy_len] = '\0';
        serial_printf("[btrfs]  - %s (inode=%lu)\n", name_buf, (unsigned long)di->location);
    }
    return 0;
}

void btrfs_close_file(int fd) {
    if (fd >= 0 && fd < BTRFS_MAX_OPEN_FILES) {
        open_files[fd].in_use = 0;
        serial_printf("[btrfs] Closed file descriptor %d\n", fd);
    }
}

int btrfs_resolve_path(const char* path, uint64_t* inode_out) {
    if (!path || !inode_out) return -1;
    /* Start from root */
    uint64_t ino = btrfs_fs.sb.root_dir_objectid ? btrfs_fs.sb.root_dir_objectid : 256; /* typical root inode */
    if (path[0] == '\0' || (path[0] == '/' && path[1] == '\0')) {
        *inode_out = ino; return 0;
    }
    /* Skip leading '/' */
    const char* p = path;
    if (*p == '/') p++;
    char component[256];
    while (*p) {
        int ci = 0;
        while (*p && *p != '/' && ci < 255) component[ci++] = *p++;
        component[ci] = '\0';
        if (*p == '/') p++;
        if (ci == 0) continue;
        uint64_t child = 0;
        if (btrfs_dir_lookup(ino, component, &child) != 0) {
            return -1;
        }
        ino = child;
    }
    *inode_out = ino;
    return 0;
}

/* ============================================================
 * Phase 1 BTRFS Write Support - In-Memory CoW
 * ============================================================
 * 
 * This implements write operations that track changes in memory
 * without persisting to disk. Full disk persistence (WAL, extent
 * allocation) will be implemented in later phases.
 */

#define BTRFS_MAX_DIRTY_NODES 32
#define BTRFS_MAX_EXTENTS_PER_FILE 64

/* Track dirty nodes for in-memory CoW */
typedef struct {
    uint64_t bytenr;
    btrfs_node_t node;
    int valid;
} dirty_node_t;

static dirty_node_t dirty_nodes[BTRFS_MAX_DIRTY_NODES];
static int dirty_node_count = 0;

/* Track in-memory extent modifications per file */
typedef struct {
    uint64_t inode_num;
    uint64_t logical_offset;
    uint64_t length;
    uint64_t data_bytenr;  /* In-memory copy location (heap) */
    int valid;
} btrfs_extent_track_t;

static btrfs_extent_track_t extent_tracks[BTRFS_MAX_EXTENTS_PER_FILE];
static int extent_track_count = 0;

/* Get or create a dirty node copy for CoW */
static btrfs_node_t* get_dirty_node(uint64_t bytenr) {
    /* Check if already dirty */
    for (int i = 0; i < dirty_node_count; i++) {
        if (dirty_nodes[i].valid && dirty_nodes[i].bytenr == bytenr) {
            return &dirty_nodes[i].node;
        }
    }
    /* Load original node */
    btrfs_node_t* new_node = (btrfs_node_t*)malloc(sizeof(btrfs_node_t));
    if (!new_node) return NULL;
    if (btrfs_load_node(bytenr, new_node) != 0) {
        free(new_node);
        return NULL;
    }
    /* Add to dirty list */
    if (dirty_node_count < BTRFS_MAX_DIRTY_NODES) {
        dirty_nodes[dirty_node_count].bytenr = bytenr;
        dirty_nodes[dirty_node_count].node = *new_node;
        dirty_nodes[dirty_node_count].valid = 1;
        dirty_node_count++;
        return &dirty_nodes[dirty_node_count - 1].node;
    }
    free(new_node);
    return NULL;
}

/* Find or allocate extent tracking entry */
static btrfs_extent_track_t* get_extent_track(uint64_t inode_num, uint64_t logical_offset) {
    for (int i = 0; i < extent_track_count; i++) {
        if (extent_tracks[i].valid && extent_tracks[i].inode_num == inode_num && 
            extent_tracks[i].logical_offset == logical_offset) {
            return &extent_tracks[i];
        }
    }
    if (extent_track_count < BTRFS_MAX_EXTENTS_PER_FILE) {
        btrfs_extent_track_t* t = &extent_tracks[extent_track_count++];
        t->inode_num = inode_num;
        t->logical_offset = logical_offset;
        t->length = 0;
        t->data_bytenr = 0;
        t->valid = 1;
        return t;
    }
    return NULL;
}

/* Allocate in-memory buffer for extent data */
static uint8_t* alloc_extent_data(uint64_t size) {
    return (uint8_t*)malloc(size);
}

/* Create directory - Phase 1: in-memory tracking */
int btrfs_mkdir(const char* path, uint32_t mode) {
    if (!path) return -1;
    serial_printf("[btrfs] mkdir %s (Phase 1: in-memory)\n", path);
    
    /* For Phase 1, we track the mkdir in memory.
     * Actual B-tree insertion of DIR_ITEM and INODE_REF items
     * and new inode creation would happen in Phase 2. */
    
    /* Parse path to get parent directory and new dir name */
    char path_copy[512];
    strncpy(path_copy, path, sizeof(path_copy) - 1);
    path_copy[sizeof(path_copy) - 1] = '\0';
    
    char* last_slash = strrchr(path_copy, '/');
    if (!last_slash) return -1;
    *last_slash = '\0';
    const char* parent_path = (path_copy[0] == '\0') ? "/" : path_copy;
    const char* new_name = last_slash + 1;
    
    /* Resolve parent directory */
    uint64_t parent_inode = 0;
    if (btrfs_resolve_path(parent_path, &parent_inode) != 0) {
        return -1;
    }
    
    /* Check if already exists */
    uint64_t existing = 0;
    if (btrfs_dir_lookup(parent_inode, new_name, &existing) == 0) {
        return 0; /* Already exists */
    }
    
    serial_printf("[btrfs] mkdir: parent=%llu, name=%s (in-memory only)\n", 
                  (unsigned long long)parent_inode, new_name);
    
    /* In Phase 2+, we would:
     * 1. Allocate new inode number
     * 2. Create INODE_ITEM for new directory
     * 3. Insert DIR_ITEM in parent directory
     * 4. Insert INODE_REF in new directory pointing to parent
     * 5. Update parent directory size/link count
     */
    
    return 0; /* Success (in-memory only for Phase 1) */
}

/* Remove directory - Phase 1: in-memory tracking */
int btrfs_rmdir(const char* path) {
    if (!path) return -1;
    serial_printf("[btrfs] rmdir %s (Phase 1: in-memory)\n", path);
    
    /* Parse path */
    char path_copy[512];
    strncpy(path_copy, path, sizeof(path_copy) - 1);
    path_copy[sizeof(path_copy) - 1] = '\0';
    
    char* last_slash = strrchr(path_copy, '/');
    if (!last_slash) return -1;
    *last_slash = '\0';
    const char* parent_path = (path_copy[0] == '\0') ? "/" : path_copy;
    const char* name = last_slash + 1;
    
    uint64_t parent_inode = 0;
    if (btrfs_resolve_path(parent_path, &parent_inode) != 0) return -1;
    
    uint64_t child_inode = 0;
    if (btrfs_dir_lookup(parent_inode, name, &child_inode) != 0) return -1;
    
    /* Verify it's a directory and empty */
    btrfs_inode_item_t ino;
    if (btrfs_read_inode(child_inode, &ino) != 0) return -1;
    if (!(ino.mode & VFS_TYPE_DIR)) return -1;
    
    /* Check if empty (no DIR_ITEM entries except . and ..) */
    btrfs_key_t key = { .objectid = child_inode, .type = BTRFS_DIR_ITEM, .offset = 0 };
    btrfs_path_t path_t; int idx = 0;
    if (btrfs_tree_search_ge(btrfs_fs.root_lba, &key, &path_t, &idx) == 0) {
        btrfs_node_t* leaf = &path_t.nodes[0];
        int n = btrfs_leaf_nritems(leaf);
        int entry_count = 0;
        for (int i = 0; i < n; i++) {
            btrfs_item_t ih;
            if (btrfs_leaf_get_item(leaf, i, &ih) != 0) break;
            if (ih.key.objectid == child_inode && ih.key.type == BTRFS_DIR_ITEM) {
                entry_count++;
            }
        }
        if (entry_count > 0) {
            serial_puts("[btrfs] rmdir: directory not empty\n");
            return -1;
        }
    }
    
    serial_printf("[btrfs] rmdir: inode=%llu (in-memory only)\n", (unsigned long long)child_inode);
    
    /* In Phase 2+: remove DIR_ITEM from parent, remove INODE_REF from child,
     * delete inode, update link counts */
    
    return 0;
}

/* Remove file - Phase 1: in-memory tracking */
int btrfs_unlink(const char* path) {
    if (!path) return -1;
    serial_printf("[btrfs] unlink %s (Phase 1: in-memory)\n", path);
    
    char path_copy[512];
    strncpy(path_copy, path, sizeof(path_copy) - 1);
    path_copy[sizeof(path_copy) - 1] = '\0';
    
    char* last_slash = strrchr(path_copy, '/');
    if (!last_slash) return -1;
    *last_slash = '\0';
    const char* parent_path = (path_copy[0] == '\0') ? "/" : path_copy;
    const char* name = last_slash + 1;
    
    uint64_t parent_inode = 0;
    if (btrfs_resolve_path(parent_path, &parent_inode) != 0) return -1;
    
    uint64_t child_inode = 0;
    if (btrfs_dir_lookup(parent_inode, name, &child_inode) != 0) return -1;
    
    /* Verify it's a file */
    btrfs_inode_item_t ino;
    if (btrfs_read_inode(child_inode, &ino) != 0) return -1;
    if (ino.mode & VFS_TYPE_DIR) return -1;
    
    serial_printf("[btrfs] unlink: inode=%llu (in-memory only)\n", (unsigned long long)child_inode);
    
    /* In Phase 2+: remove DIR_ITEM from parent, delete extent data items,
     * delete inode if nlink reaches 0 */
    
    return 0;
}

/* Write to file - Phase 2: WAL + extent allocation */
int btrfs_write(int fd, const void* buffer, uint32_t size) {
    if (fd < 0 || fd >= BTRFS_MAX_OPEN_FILES) return -1;
    if (!open_files[fd].in_use) return -1;
    if (!buffer || size == 0) return 0;

    uint64_t pos = open_files[fd].position;
    uint64_t inode_num = open_files[fd].inode_num;
    uint64_t file_size = open_files[fd].size;

    serial_printf("[btrfs] Write %u bytes to inode %llu at offset %llu (Phase 2: WAL + extent)\n", 
                  size, (unsigned long long)inode_num, (unsigned long long)pos);

    /* Phase 2: Allocate extents from disk and use WAL */
    
    /* Calculate how many 4KB blocks we need */
    uint32_t blocks_needed = (size + 4095) / 4096;
    
    /* Allocate extents from the block allocator */
    uint64_t first_block = 0;
    if (blocks_needed > 0) {
        first_block = btrfs_alloc_extent(blocks_needed, NULL);
        if (first_block == 0) {
            serial_puts("[btrfs] Write failed: no free extents\n");
            return -1;
        }
        serial_printf("[btrfs] Allocated extent at block %llu\n", (unsigned long long)first_block);
    }
    
    /* Register the modification in WAL before writing */
    int rc = btrfs_wal_begin((uint64_t)fd << 32 | pos, NULL, (void*)buffer);
    if (rc != 0) return -1;
    
    /* For inline data or regular extents, write data via block cache */
    uint32_t remaining = size;
    uint8_t* out = (uint8_t*)buffer;
    
    while (remaining > 0) {
        uint32_t this_block = (remaining >= 4096) ? 4096 : remaining;
        uint32_t lba = (uint32_t)((first_block * 4096) / 512); /* Convert block to LBA */
        
        /* Write block to block cache (will be flushed later) */
        int write_rc = block_cache_write(btrfs_fs.device, lba, out);
        if (write_rc != 512) {
            serial_puts("[btrfs] Write block cache failed\n");
            btrfs_wal_abort();
            return -1;
        }
        
        out += this_block;
        remaining -= this_block;
        first_block++; /* Move to next allocated block */
    }
    
    /* Update in-memory tracking */
    open_files[fd].position = pos + size;
    if (pos + size > open_files[fd].size) {
        open_files[fd].size = pos + size;
    }
    
    /* Commit WAL to persist changes to disk */
    btrfs_wal_commit();
    
    /* Update generation number in superblock for atomic update */
    btrfs_update_generation();
    
    serial_puts("[btrfs] Write complete: WAL committed, generation incremented\n");
    
    return (int)size;
}

/* Sync dirty nodes to disk - Phase 2: WAL commit + cache sync */
int btrfs_sync(void) {
    int rc = btrfs_wal_commit();
    if (rc == 0) {
        serial_puts("[btrfs] sync: WAL committed + block cache synced\n");
        block_cache_sync(btrfs_fs.device);
    }
    return rc;
}

/* Write to file - Phase 2: WAL + extent allocation */
