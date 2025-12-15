#include "btrfs.h"
#include "btrfs_tree.h"
#include "../block.h"
#include "../serial.h"
#include "../heap.h"
#include "../panic.h"
#include "../string.h"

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

    /* Read superblock (assume at LBA 0) via block layer */
    uint8_t buffer[512];
    if (block_read(device, 0, 1, buffer) != 1) {
        serial_puts("[btrfs] Failed to read superblock\n");
        return -1;
    }
    
    /* Copy superblock */
    memcpy(&btrfs_fs.sb, buffer, sizeof(btrfs_superblock_t));
    
    /* Verify magic number - simplified check for initial impl */
    if (btrfs_fs.sb.magic[0] != 0x5F ||
        btrfs_fs.sb.magic[1] != 0x42 ||
        btrfs_fs.sb.magic[2] != 0x48) {
        serial_puts("[btrfs] Invalid superblock signature\n");
        return -1;
    }
    
    serial_printf("[btrfs] Filesystem mounted successfully\n");
    serial_printf("[btrfs] Total size: %d bytes\n", btrfs_fs.sb.total_bytes);
    serial_printf("[btrfs] Used: %d bytes\n", btrfs_fs.sb.bytes_used);
    serial_printf("[btrfs] Sector size: %d, Node size: %d\n",
                 btrfs_fs.sb.sectorsize, btrfs_fs.sb.nodesize);
    
    btrfs_fs.root_lba = btrfs_fs.sb.root; /* bytenr of root */
    
    return 0;
}

int btrfs_read_inode(uint64_t inode_num, btrfs_inode_item_t* inode) {
    if (!inode) return -1;
    
    serial_printf("[btrfs] Reading inode %d\n", inode_num);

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
    
    /* Read from current position (simplified: support inline or single regular extent at exact offset) */
    uint64_t pos = open_files[fd].position;
    uint64_t inode_num = open_files[fd].inode_num;
    serial_printf("[btrfs] Reading %d bytes from inode %d at offset %d\n", size, inode_num, pos);

    /* Find nearest extent: first >= key, or previous if needed */
    btrfs_key_t key = { .objectid = inode_num, .type = BTRFS_EXTENT_DATA, .offset = pos };
    btrfs_path_t path; int idx = 0;
    if (btrfs_tree_search_ge(btrfs_fs.root_lba, &key, &path, &idx) != 0) return 0;

    btrfs_node_t* leaf = &path.nodes[0];
    btrfs_item_t ih;
    int n = btrfs_leaf_nritems(leaf);
    int use_index = -1;
    if (idx < n) {
        /* Check if exact or need previous */
        btrfs_item_t tmp; if (btrfs_leaf_get_item(leaf, idx, &tmp) == 0) {
            int cmp = btrfs_key_cmp(&tmp.key, &key);
            if (cmp == 0) use_index = idx; /* exact */
            else if (cmp > 0 && idx - 1 >= 0) use_index = idx - 1; /* previous in same leaf */
        }
    } else if (n > 0) {
        use_index = n - 1; /* last in this leaf */
    }
    if (use_index < 0) {
        /* Move to previous leaf's last item */
        if (btrfs_path_prev_leaf(btrfs_fs.root_lba, &path) != 0) return 0;
        leaf = &path.nodes[0];
        n = btrfs_leaf_nritems(leaf);
        if (n == 0) return 0;
        use_index = n - 1;
    }

    if (btrfs_leaf_get_item(leaf, use_index, &ih) != 0) return 0;
    if (ih.key.objectid != inode_num || ih.key.type != BTRFS_EXTENT_DATA) return 0;
    uint8_t* payload = (uint8_t*)btrfs_leaf_item_ptr(leaf, &ih);
    if (!payload) return 0;

    btrfs_extent_data_t* ed = (btrfs_extent_data_t*)payload;
    uint32_t header_size = sizeof(btrfs_extent_data_t);
    uint32_t remaining = size;
    uint32_t read_total = 0;
    if (ed->type == 0) {
        /* Inline data follows header */
        uint32_t inline_len = ih.size > header_size ? (ih.size - header_size) : 0;
        uint32_t to_copy = remaining < inline_len ? remaining : inline_len;
        memcpy(buffer, payload + header_size, to_copy);
        open_files[fd].position += to_copy;
        return (int)to_copy;
    } else {
        /* Regular extent payload */
        btrfs_file_extent_t* fe = (btrfs_file_extent_t*)(payload + header_size);
        uint64_t within = (pos >= fe->offset) ? (pos - fe->offset) : 0;
        uint64_t avail = (within < fe->num_bytes) ? (fe->num_bytes - within) : 0;
        uint32_t to_copy = (uint32_t)((avail < remaining) ? avail : remaining);
        if (to_copy == 0) return 0;

        uint64_t phys = fe->disk_bytenr + within; /* physical bytenr */
        uint32_t lba = (uint32_t)(phys / 512ULL);
        uint32_t lba_off = (uint32_t)(phys % 512ULL);
        /* Read minimal whole sectors into a temp bounce buffer */
        uint32_t first = lba;
        uint32_t last = (uint32_t)((phys + to_copy + 511ULL) / 512ULL);
        uint16_t count = (uint16_t)(last - first);
        uint32_t bytes = (uint32_t)count * 512U;
        uint8_t* bounce = (uint8_t*)malloc(bytes);
        if (!bounce) return 0;
        if (block_read(btrfs_fs.device, first, count, bounce) != count) {
            free(bounce);
            return 0;
        }
        memcpy((uint8_t*)buffer, bounce + lba_off, to_copy);
        free(bounce);
        open_files[fd].position += to_copy;
        return (int)to_copy;
    }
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
        const char* nm = (const char*)((uint8_t*)di + sizeof(btrfs_dir_item_t));
        char name_buf[256];
        int len = (di->name_len < 255) ? di->name_len : 255;
        memcpy(name_buf, nm, len);
        name_buf[len] = '\0';
        serial_printf("[btrfs]  - %s (inode=%d)\n", name_buf, (uint64_t)di->location);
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
