#include "btrfs.h"
#include "btrfs_tree.h"
#include "../block.h"
#include "../serial.h"
#include "../heap.h"
#include "../panic.h"
#include "../string.h"
#include "../crypto.h"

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
    uint8_t buffer[4096];
    /* Read full 4KB superblock (some btrfs metadata spans the full sector) */
    if (block_read(device, 0, 8, buffer) != 8) {
        serial_puts("[btrfs] Failed to read superblock\n");
        return -1;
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
            if (block_read(btrfs_fs.device, lba, count, bounce) != count) {
                free(bounce);
                break;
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
