#include <fs/btrfs.h>
#include <fs/btrfs_tree.h>
#include <fs/btrfs_journal.h>
#include <fs/btrfs_alloc.h>
#include <drivers/block.h>
#include <drivers/block_cache.h>
#include <drivers/serial.h>
#include <fs/vfs.h>
#include <mm/heap.h>
#include <panic.h>
#include <lib/string.h>
#include <crypto.h>

btrfs_fs_t btrfs_fs;
btrfs_file_t open_files[BTRFS_MAX_OPEN_FILES];

/* Node buffers for the three trees the read path touches. They live in BSS so
 * tree walks never consume the 8 KiB kernel task stack. The read path is
 * single-reader in this kernel: the shell is the only concurrent caller and it
 * never re-enters btrfs. */
static btrfs_node_t meta_leaf;   /* chunk tree and root tree */
static btrfs_node_t fs_leaf;     /* filesystem tree */
static btrfs_node_t csum_leaf;   /* checksum tree */

/* VFS operations for btrfs */
static int btrfs_vfs_mount(const char* device) {
    return btrfs_mount(device);
}

static int btrfs_vfs_open(const char* path) {
    (void)path;
    /* The VFS layer calls btrfs_open() directly for non-/mem, non-/dev paths. */
    return 0;
}

static int btrfs_vfs_close(int fd) {
    (void)fd;
    return 0;
}

static vfs_ops_t btrfs_ops = {
    .mount = btrfs_vfs_mount,
    .unmount = NULL,
    .open = btrfs_vfs_open,
    .close = btrfs_vfs_close,
    .read = NULL,
    .write = NULL,
    .stat = NULL,
    .readdir = NULL,
    .mkdir = NULL,
    .rmdir = NULL,
    .unlink = NULL,
};

static void reset_mount_state(void) {
    const char* saved_device = btrfs_fs.device;
    char saved_path[sizeof(btrfs_fs.mount_path)];
    memcpy(saved_path, btrfs_fs.mount_path, sizeof(saved_path));

    memset(&btrfs_fs, 0, sizeof(btrfs_fs_t));
    memset(open_files, 0, sizeof(open_files));

    btrfs_fs.device = saved_device;
    if (saved_path[0] == '\0') {
        strncpy(btrfs_fs.mount_path, "/disk", sizeof(btrfs_fs.mount_path) - 1);
    } else {
        memcpy(btrfs_fs.mount_path, saved_path, sizeof(btrfs_fs.mount_path));
    }
    btrfs_fs.mount_path[sizeof(btrfs_fs.mount_path) - 1] = '\0';
}

void btrfs_init(void) {
    serial_puts("[btrfs] Initializing Btrfs filesystem support\n");
    memset(&btrfs_fs, 0, sizeof(btrfs_fs_t));
    strncpy(btrfs_fs.mount_path, "/disk", sizeof(btrfs_fs.mount_path) - 1);
    memset(open_files, 0, sizeof(open_files));
    vfs_register("btrfs", &btrfs_ops);
}

btrfs_fs_t* btrfs_get_fs(void) {
    return &btrfs_fs;
}

int btrfs_is_mounted(void) {
    return btrfs_fs.mounted;
}

void btrfs_set_mount_path(const char* path) {
    if (!path || path[0] != '/') return;
    strncpy(btrfs_fs.mount_path, path, sizeof(btrfs_fs.mount_path) - 1);
    btrfs_fs.mount_path[sizeof(btrfs_fs.mount_path) - 1] = '\0';
    size_t len = strlen(btrfs_fs.mount_path);
    while (len > 1 && btrfs_fs.mount_path[len - 1] == '/') {
        btrfs_fs.mount_path[--len] = '\0';
    }
}

int btrfs_map_logical(uint64_t logical, uint64_t* physical) {
    if (!physical) return -1;
    for (int i = 0; i < btrfs_fs.chunk_count; i++) {
        btrfs_chunk_map_t* map = &btrfs_fs.chunks[i];
        if (!map->used) continue;
        if (logical >= map->logical && logical < map->logical + map->length) {
            *physical = map->physical + (logical - map->logical);
            return 0;
        }
    }
    serial_printf("[btrfs] Logical address %llx is not mapped\n",
                  (unsigned long long)logical);
    return -1;
}

static int add_chunk_map(const btrfs_key_t* key, const btrfs_chunk_t* chunk,
                         const btrfs_stripe_t* stripe) {
    if (btrfs_fs.chunk_count >= BTRFS_MAX_CHUNK_MAPS) {
        serial_puts("[btrfs] Too many chunk mappings\n");
        return -1;
    }
    if (chunk->num_stripes != 1) {
        serial_printf("[btrfs] Unsupported chunk stripe count %u\n", chunk->num_stripes);
        return -1;
    }
    if (chunk->type & BTRFS_BLOCK_GROUP_PROFILE_MASK) {
        serial_printf("[btrfs] Unsupported chunk profile %llx\n",
                      (unsigned long long)chunk->type);
        return -1;
    }
    if (chunk->length == 0 || (chunk->length & 0xFFF) != 0) {
        serial_printf("[btrfs] Invalid chunk length %llx\n",
                      (unsigned long long)chunk->length);
        return -1;
    }
    if (stripe->devid != 1) {
        serial_printf("[btrfs] Unsupported stripe device id %llu\n",
                      (unsigned long long)stripe->devid);
        return -1;
    }
    btrfs_chunk_map_t* map = &btrfs_fs.chunks[btrfs_fs.chunk_count++];
    map->logical = key->offset;
    map->length = chunk->length;
    map->physical = stripe->offset;
    map->type = chunk->type;
    map->owner = chunk->owner;
    map->used = 1;
    serial_printf("[btrfs] Chunk logical=%llx length=%llx physical=%llx type=%llx\n",
                  (unsigned long long)map->logical,
                  (unsigned long long)map->length,
                  (unsigned long long)map->physical,
                  (unsigned long long)map->type);
    return 0;
}

/* The superblock's system chunk array is a sequence of (disk key, chunk,
 * stripe) records that bootstrap logical-to-physical translation before the
 * chunk tree can be read. */
static int parse_system_chunk_array(void) {
    uint32_t size = btrfs_fs.sys_chunk_array_size;
    const uint8_t* array = btrfs_fs.sys_chunk_array;
    uint32_t offset = 0;

    while (offset + sizeof(btrfs_key_t) + sizeof(btrfs_chunk_t) <= size) {
        const btrfs_key_t* key = (const btrfs_key_t*)(array + offset);
        offset += sizeof(btrfs_key_t);
        const btrfs_chunk_t* chunk = (const btrfs_chunk_t*)(array + offset);
        uint32_t chunk_bytes = sizeof(btrfs_chunk_t) +
                               (uint32_t)chunk->num_stripes * sizeof(btrfs_stripe_t);
        if (offset + chunk_bytes > size) {
            serial_puts("[btrfs] System chunk array entry overruns the superblock\n");
            return -1;
        }
        const btrfs_stripe_t* stripe =
            (const btrfs_stripe_t*)(array + offset + sizeof(btrfs_chunk_t));

        if (key->type != BTRFS_CHUNK_ITEM) {
            serial_printf("[btrfs] Unexpected system chunk key type %u\n", key->type);
            return -1;
        }
        if (add_chunk_map(key, chunk, stripe) != 0) return -1;
        offset += chunk_bytes;
    }
    if (offset != size) {
        serial_printf("[btrfs] System chunk array has %u trailing bytes\n",
                      size - offset);
        return -1;
    }
    if (btrfs_fs.chunk_count == 0) {
        serial_puts("[btrfs] System chunk array did not contain a usable chunk\n");
        return -1;
    }
    return 0;
}

static int read_superblock(const char* device) {
    uint8_t raw[BTRFS_SUPER_INFO_SIZE];
    uint32_t first_lba = (uint32_t)(BTRFS_SUPER_INFO_OFFSET / 512ULL);

    for (uint32_t i = 0; i < BTRFS_SUPER_INFO_SIZE / 512; i++) {
        if (block_cache_read(device, first_lba + i, raw + i * 512) != 512) {
            serial_printf("[btrfs] Failed to read superblock sector %u\n", i);
            return -1;
        }
    }
    if (btrfs_verify_superblock(raw, &btrfs_fs.sb) != 0) return -1;

    btrfs_fs.sys_chunk_array_size = btrfs_fs.sb.sys_chunk_array_size;
    memcpy(btrfs_fs.sys_chunk_array, raw + BTRFS_SYS_CHUNK_ARRAY_OFFSET,
           btrfs_fs.sys_chunk_array_size);
    return 0;
}

static int load_root_item(uint64_t root_tree, uint64_t objectid,
                          btrfs_root_item_t* out, int required) {
    btrfs_key_t key = { .objectid = objectid, .type = BTRFS_ROOT_ITEM, .offset = 0 };
    void* payload = NULL;
    uint32_t size = 0;
    if (btrfs_lookup_item(root_tree, &key, &meta_leaf, NULL, &payload, &size) != 0) {
        if (required) {
            serial_printf("[btrfs] Root item %llu not found\n",
                          (unsigned long long)objectid);
        }
        return -1;
    }
    if (size < sizeof(btrfs_root_item_t)) {
        serial_printf("[btrfs] Root item %llu is truncated (%u bytes)\n",
                      (unsigned long long)objectid, size);
        return -1;
    }
    memcpy(out, payload, sizeof(*out));
    if (out->bytenr == 0 || out->level >= BTRFS_MAX_LEVEL) {
        serial_printf("[btrfs] Root item %llu has invalid bytenr/level\n",
                      (unsigned long long)objectid);
        return -1;
    }
    return 0;
}

static int validate_tree_root(uint64_t bytenr, uint8_t expected_level,
                              uint64_t expected_owner, btrfs_node_t* leaf) {
    if (btrfs_load_node(bytenr, leaf) != 0) return -1;
    if (leaf->hdr->level != expected_level || leaf->hdr->owner != expected_owner) {
        serial_printf("[btrfs] Tree root %llx has unexpected level/owner (%u/%llu)\n",
                      (unsigned long long)bytenr, leaf->hdr->level,
                      (unsigned long long)leaf->hdr->owner);
        return -1;
    }
    return 0;
}

int btrfs_mount(const char* device) {
    if (!device || !device[0]) return -1;

    serial_printf("[btrfs] Mounting read-only from %s at %s\n",
                  device, btrfs_fs.mount_path);
    reset_mount_state();
    btrfs_fs.device = device;
    btrfs_tree_cache_reset();

    if (read_superblock(device) != 0) {
        serial_puts("[btrfs] Superblock validation failed\n");
        goto fail;
    }

    /* A committed transaction must reach the tree blocks before any root is
     * read. Replay is bounded to the journal area and checks every checksum. */
    if (btrfs_journal_replay() != 0) {
        serial_puts("[btrfs] Journal replay failed\n");
        goto fail;
    }

    /* Re-read after replay: a future transaction can update the superblock
     * (root pointers and generation), so the cached copy may be stale. */
    if (btrfs_journal_state() == BTRFS_JOURNAL_STATE_APPLIED &&
        read_superblock(device) != 0) {
        serial_puts("[btrfs] Superblock refresh after journal replay failed\n");
        goto fail;
    }

    size_t label_len = 0;
    while (label_len < BTRFS_LABEL_SIZE && btrfs_fs.sb.label[label_len] != '\0') {
        label_len++;
    }
    if (label_len >= sizeof(btrfs_fs.label)) label_len = sizeof(btrfs_fs.label) - 1;
    memcpy(btrfs_fs.label, btrfs_fs.sb.label, label_len);
    btrfs_fs.label[label_len] = '\0';
    btrfs_fs.generation = btrfs_fs.sb.generation;

    if (parse_system_chunk_array() != 0) {
        serial_puts("[btrfs] Chunk map validation failed\n");
        goto fail;
    }

    btrfs_fs.mounted = 1;

    /* Validate every tree root now so corruption is reported at mount time. */
    if (validate_tree_root(btrfs_fs.sb.chunk_root, btrfs_fs.sb.chunk_root_level,
                           BTRFS_CHUNK_TREE_OBJECTID, &meta_leaf) != 0) {
        serial_puts("[btrfs] Chunk tree root is unreadable\n");
        goto fail;
    }
    /* New tree blocks copy the chunk UUID from the chunk tree root so they
     * describe the same chunk as the blocks produced by mkfs. */
    memcpy(btrfs_fs.chunk_uuid, meta_leaf.hdr->chunk_uuid, 16);
    if (validate_tree_root(btrfs_fs.sb.root, btrfs_fs.sb.root_level,
                           BTRFS_ROOT_TREE_OBJECTID, &meta_leaf) != 0) {
        serial_puts("[btrfs] Root tree is unreadable\n");
        goto fail;
    }

    btrfs_root_item_t fs_root_item;
    btrfs_root_item_t csum_root_item;
    btrfs_root_item_t extent_root_item;
    if (load_root_item(btrfs_fs.sb.root, BTRFS_FS_TREE_OBJECTID, &fs_root_item, 1) != 0 ||
        load_root_item(btrfs_fs.sb.root, BTRFS_CSUM_TREE_OBJECTID, &csum_root_item, 1) != 0) {
        goto fail;
    }

    btrfs_fs.fs_root = fs_root_item.bytenr;
    btrfs_fs.fs_root_level = fs_root_item.level;
    btrfs_fs.csum_root = csum_root_item.bytenr;
    btrfs_fs.csum_root_level = csum_root_item.level;
    btrfs_fs.extent_root = 0;
    btrfs_fs.extent_root_level = 0;
    btrfs_fs.root_dirid = fs_root_item.root_dirid ? fs_root_item.root_dirid
                                                   : BTRFS_FIRST_FREE_OBJECTID;

    if (validate_tree_root(btrfs_fs.fs_root, btrfs_fs.fs_root_level,
                           BTRFS_FS_TREE_OBJECTID, &fs_leaf) != 0) {
        serial_puts("[btrfs] Filesystem tree root is corrupt\n");
        goto fail;
    }
    if (validate_tree_root(btrfs_fs.csum_root, btrfs_fs.csum_root_level,
                           BTRFS_CSUM_TREE_OBJECTID, &csum_leaf) != 0) {
        serial_puts("[btrfs] Checksum tree root is corrupt\n");
        goto fail;
    }

    /* The extent tree is present on NovaT-extended images (S2/S3/A3 allocation
     * bookkeeping). Standard fixtures and mkfs images may omit it; a read-only
     * mount ignores it and a writable mount creates it on the first commit. */
    if (load_root_item(btrfs_fs.sb.root, BTRFS_EXTENT_TREE_OBJECTID,
                       &extent_root_item, 0) == 0) {
        btrfs_fs.extent_root = extent_root_item.bytenr;
        btrfs_fs.extent_root_level = extent_root_item.level;
        if (validate_tree_root(btrfs_fs.extent_root,
                               btrfs_fs.extent_root_level,
                               BTRFS_EXTENT_TREE_OBJECTID, &csum_leaf) != 0) {
            serial_puts("[btrfs] Extent tree root is corrupt\n");
            goto fail;
        }
    }

    serial_printf("[btrfs] Mounted label=\"%s\" generation=%llu\n",
                  btrfs_fs.label, (unsigned long long)btrfs_fs.generation);
    serial_printf("[btrfs] Total size: %lu bytes, used: %lu bytes\n",
                  (unsigned long)btrfs_fs.sb.total_bytes,
                  (unsigned long)btrfs_fs.sb.bytes_used);
    serial_printf("[btrfs] FS tree at %llx (level %u), csum tree at %llx (level %u)\n",
                  (unsigned long long)btrfs_fs.fs_root, btrfs_fs.fs_root_level,
                  (unsigned long long)btrfs_fs.csum_root, btrfs_fs.csum_root_level);
    serial_printf("[btrfs] Root directory inode %llu, %d chunk mapping(s)\n",
                  (unsigned long long)btrfs_fs.root_dirid, btrfs_fs.chunk_count);
    return 0;

fail:
    btrfs_fs.mounted = 0;
    btrfs_tree_cache_reset();
    return -1;
}

int btrfs_mount_rw(const char* device) {
    if (btrfs_mount(device) != 0) return -1;

    if (btrfs_alloc_load() != 0) {
        serial_puts("[btrfs] writable mount requires a NovaT allocator state "
                    "block; image remains read-only\n");
        btrfs_fs.mounted = 0;
        btrfs_tree_cache_reset();
        return -1;
    }
    if (!(btrfs_fs.sb.incompat_flags &
          BTRFS_FEATURE_INCOMPAT_SKINNY_METADATA)) {
        serial_puts("[btrfs] writable mount requires SKINNY_METADATA for the "
                    "extent tree; image remains read-only\n");
        btrfs_fs.mounted = 0;
        btrfs_tree_cache_reset();
        return -1;
    }
    btrfs_fs.writable = 1;
    serial_printf("[btrfs] Mounted read-write at %s\n", btrfs_fs.mount_path);
    return 0;
}

int btrfs_read_inode(uint64_t inode_num, btrfs_inode_item_t* inode) {
    if (!inode || !btrfs_fs.mounted) return -1;

    btrfs_key_t key = { .objectid = inode_num, .type = BTRFS_INODE_ITEM, .offset = 0 };
    void* payload = NULL;
    uint32_t size = 0;
    if (btrfs_lookup_item(btrfs_fs.fs_root, &key, &fs_leaf, NULL, &payload, &size) != 0) {
        serial_printf("[btrfs] Inode %llu not found\n", (unsigned long long)inode_num);
        return -1;
    }
    if (size < sizeof(btrfs_inode_item_t)) {
        serial_printf("[btrfs] Inode %llu item is truncated (%u bytes)\n",
                      (unsigned long long)inode_num, size);
        return -1;
    }
    memcpy(inode, payload, sizeof(*inode));
    return 0;
}

int btrfs_resolve_path(const char* path, uint64_t* inode_out) {
    if (!path || !inode_out || !btrfs_fs.mounted) return -1;

    const char* mount = btrfs_fs.mount_path;
    size_t mount_len = strlen(mount);

    if (strncmp(path, mount, mount_len) != 0) return -1;
    const char* p = path + mount_len;
    if (*p != '\0' && *p != '/') return -1;

    uint64_t ino = btrfs_fs.root_dirid;
    if (*p == '\0' || (p[0] == '/' && p[1] == '\0')) {
        *inode_out = ino;
        return 0;
    }

    char component[256];
    while (*p) {
        if (*p == '/') { p++; continue; }
        size_t ci = 0;
        while (*p && *p != '/') {
            if (ci + 1 >= sizeof(component)) return -1;
            component[ci++] = *p++;
        }
        component[ci] = '\0';

        if (strcmp(component, ".") == 0) continue;
        if (strcmp(component, "..") == 0) {
            /* Parent links are not resolved; only the root has a known parent. */
            if (ino == btrfs_fs.root_dirid) continue;
            return -1;
        }

        uint64_t child = 0;
        if (btrfs_dir_lookup(ino, component, &child, &fs_leaf) != 0) {
            serial_printf("[btrfs] Path component \"%s\" not found\n", component);
            return -1;
        }
        ino = child;
    }
    *inode_out = ino;
    return 0;
}

int btrfs_open(const char* path) {
    if (!path || !btrfs_fs.mounted) return -1;

    uint64_t inode_num = 0;
    if (btrfs_resolve_path(path, &inode_num) != 0) return -1;

    btrfs_inode_item_t ino;
    if (btrfs_read_inode(inode_num, &ino) != 0) return -1;
    if ((ino.mode & 0xF000) == 0x4000) {
        serial_printf("[btrfs] Cannot open directory %s\n", path);
        return -1;
    }

    for (int i = 0; i < BTRFS_MAX_OPEN_FILES; i++) {
        if (!open_files[i].in_use) {
            open_files[i].in_use = 1;
            open_files[i].refs = 1;
            open_files[i].inode_num = inode_num;
            open_files[i].position = 0;
            open_files[i].size = ino.size;
            return i;
        }
    }
    serial_puts("[btrfs] Too many open files\n");
    return -1;
}

/* Return the BLAKE2b-256 checksum for one 4 KiB data sector from the checksum
 * tree. Csum items are keyed by (extent logical, EXTENT_CSUM, length) and hold
 * one digest per sector. */
static int btrfs_lookup_data_csum(uint64_t sector_logical, uint8_t out[BTRFS_CSUM_SIZE]) {
    btrfs_key_t key = { .objectid = sector_logical, .type = BTRFS_EXTENT_CSUM, .offset = 0 };
    btrfs_path_t path;
    int idx = 0;
    if (btrfs_tree_search_ge(btrfs_fs.csum_root, &key, &path, &idx, &csum_leaf) != 0) {
        return -1;
    }

    btrfs_item_t ih;
    int have_item = 0;

    /* The covering item has objectid <= sector_logical: prefer the first item
     * at or after the search key, then fall back to the item just before it. */
    btrfs_item_t cand;
    if (idx < btrfs_leaf_nritems(&csum_leaf) &&
        btrfs_leaf_get_item(&csum_leaf, idx, &cand) == 0 &&
        cand.key.type == BTRFS_EXTENT_CSUM &&
        cand.key.objectid <= sector_logical) {
        ih = cand;
        have_item = 1;
    } else if (idx > 0 && btrfs_leaf_get_item(&csum_leaf, idx - 1, &ih) == 0) {
        have_item = 1;
    } else if (idx == 0 &&
               btrfs_path_prev_leaf(&path, &csum_leaf) == 0) {
        int last = btrfs_leaf_nritems(&csum_leaf) - 1;
        if (last >= 0 && btrfs_leaf_get_item(&csum_leaf, last, &ih) == 0) {
            have_item = 1;
        }
    }
    if (!have_item || ih.key.type != BTRFS_EXTENT_CSUM ||
        sector_logical < ih.key.objectid ||
        sector_logical + BTRFS_SECTOR_SIZE > ih.key.objectid + ih.key.offset) {
        serial_printf("[btrfs] No data checksum covers %llx\n",
                      (unsigned long long)sector_logical);
        return -1;
    }

    void* payload = btrfs_leaf_item_ptr(&csum_leaf, &ih);
    if (!payload) return -1;
    uint64_t digest_index = (sector_logical - ih.key.objectid) / BTRFS_SECTOR_SIZE;
    uint64_t digest_offset = digest_index * BTRFS_CSUM_SIZE;
    if (digest_offset + BTRFS_CSUM_SIZE > ih.size) {
        serial_printf("[btrfs] Checksum item is too short for sector %llx\n",
                      (unsigned long long)sector_logical);
        return -1;
    }
    memcpy(out, (uint8_t*)payload + digest_offset, BTRFS_CSUM_SIZE);
    return 0;
}

/* Read an extent range, verifying each whole 4 KiB sector against the checksum
 * tree before copying the requested bytes out. */
static int read_extent_verified(uint64_t disk_bytenr, uint64_t extent_offset,
                                uint8_t* out, uint32_t length) {
    uint64_t logical = disk_bytenr + extent_offset;
    uint32_t done = 0;
    uint8_t sector[BTRFS_SECTOR_SIZE];
    uint8_t expected[BTRFS_CSUM_SIZE];

    while (done < length) {
        uint64_t sector_logical = (logical + done) & ~(uint64_t)0xFFF;
        uint32_t within = (uint32_t)((logical + done) - sector_logical);
        uint32_t to_copy = BTRFS_SECTOR_SIZE - within;
        if (to_copy > length - done) to_copy = length - done;

        uint8_t digest[BTRFS_CSUM_SIZE];
        if (btrfs_lookup_data_csum(sector_logical, expected) != 0) return -1;

        uint64_t physical = 0;
        if (btrfs_map_logical(sector_logical, &physical) != 0) return -1;
        uint32_t lba = (uint32_t)(physical / 512ULL);
        for (uint32_t i = 0; i < BTRFS_SECTOR_SIZE / 512; i++) {
            if (block_cache_read(btrfs_fs.device, lba + i, sector + i * 512) != 512) {
                serial_puts("[btrfs] Failed to read data sector\n");
                return -1;
            }
        }
        blake2b(digest, BTRFS_CSUM_SIZE, sector, BTRFS_SECTOR_SIZE);
        if (memcmp(digest, expected, BTRFS_CSUM_SIZE) != 0) {
            serial_printf("[btrfs] Data checksum mismatch at %llx\n",
                          (unsigned long long)sector_logical);
            return -1;
        }
        memcpy(out + done, sector + within, to_copy);
        done += to_copy;
    }
    return 0;
}

/* Advance to the next leaf item, crossing leaf boundaries. */
static int path_next_item(btrfs_path_t* path, int* idx) {
    int n = btrfs_leaf_nritems(&fs_leaf);
    if (*idx + 1 < n) {
        (*idx)++;
        return 0;
    }
    if (btrfs_path_next_leaf(path, &fs_leaf) != 0) return -1;
    *idx = 0;
    return 0;
}

int btrfs_read(int fd, void* buffer, uint32_t size) {
    if (fd < 0 || fd >= BTRFS_MAX_OPEN_FILES) return -1;
    if (!open_files[fd].in_use) return -1;
    if (!buffer || size == 0) return 0;

    uint64_t pos = open_files[fd].position;
    uint64_t inode_num = open_files[fd].inode_num;
    uint64_t file_size = open_files[fd].size;
    if (pos >= file_size) return 0;

    uint32_t remaining = size;
    uint8_t* out = (uint8_t*)buffer;

    btrfs_key_t key = { .objectid = inode_num, .type = BTRFS_EXTENT_DATA, .offset = 0 };
    btrfs_path_t path;
    int idx = 0;
    if (btrfs_tree_search_ge(btrfs_fs.fs_root, &key, &path, &idx, &fs_leaf) != 0) {
        return -1;
    }

    while (remaining > 0 && pos < file_size) {
        btrfs_item_t ih;
        if (btrfs_leaf_get_item(&fs_leaf, idx, &ih) != 0) goto tail_hole;

        if (ih.key.objectid != inode_num || ih.key.type != BTRFS_EXTENT_DATA) {
            /* Extents are ordered by inode: anything past this inode means the
             * remainder of the file is a hole. */
            if (ih.key.objectid != inode_num) goto tail_hole;
            if (path_next_item(&path, &idx) != 0) goto tail_hole;
            continue;
        }

        if (ih.size < sizeof(btrfs_extent_data_t)) {
            serial_puts("[btrfs] Extent item is truncated\n");
            return -1;
        }
        const btrfs_extent_data_t* ed =
            (const btrfs_extent_data_t*)btrfs_leaf_item_ptr(&fs_leaf, &ih);
        if (!ed) return -1;
        if (ed->compression != 0 || ed->encryption != 0) {
            serial_printf("[btrfs] Unsupported compressed/encrypted extent (comp=%u enc=%u)\n",
                          ed->compression, ed->encryption);
            return -1;
        }

        uint64_t ext_start = ih.key.offset;
        uint64_t ext_len = 0;
        if (ed->type == BTRFS_FILE_EXTENT_INLINE) {
            ext_len = ed->ram_bytes;
            uint32_t available = ih.size - (uint32_t)sizeof(btrfs_extent_data_t);
            if (ext_len > available) {
                serial_printf("[btrfs] Inline extent length %llu exceeds payload %u\n",
                              (unsigned long long)ext_len, available);
                return -1;
            }
        } else if (ed->type == BTRFS_FILE_EXTENT_REG ||
                   ed->type == BTRFS_FILE_EXTENT_PREALLOC) {
            ext_len = ed->num_bytes;
        } else {
            serial_printf("[btrfs] Unknown file extent type %u\n", ed->type);
            return -1;
        }

        if (ext_len == 0) {
            if (path_next_item(&path, &idx) != 0) goto tail_hole;
            continue;
        }
        uint64_t ext_end = ext_start + ext_len;

        if (ext_end <= pos) {
            if (path_next_item(&path, &idx) != 0) goto tail_hole;
            continue;
        }

        if (pos < ext_start) {
            /* Hole between the previous extent and this one. */
            uint64_t hole = ext_start - pos;
            if (hole > remaining) hole = remaining;
            if (hole > file_size - pos) hole = file_size - pos;
            memset(out, 0, (uint32_t)hole);
            out += hole;
            remaining -= (uint32_t)hole;
            pos += hole;
            continue;
        }

        uint64_t within = pos - ext_start;
        uint64_t avail = ext_end - pos;
        if (avail > remaining) avail = remaining;
        if (avail > file_size - pos) avail = file_size - pos;
        uint32_t to_copy = (uint32_t)avail;

        if (ed->type == BTRFS_FILE_EXTENT_INLINE) {
            const uint8_t* data = (const uint8_t*)ed + sizeof(btrfs_extent_data_t);
            memcpy(out, data + within, to_copy);
        } else if (ed->type == BTRFS_FILE_EXTENT_PREALLOC) {
            memset(out, 0, to_copy);
        } else {
            if (ed->disk_bytenr == 0) {
                memset(out, 0, to_copy);
            } else if (read_extent_verified(ed->disk_bytenr, ed->offset + within,
                                            out, to_copy) != 0) {
                return -1;
            }
        }

        out += to_copy;
        remaining -= to_copy;
        pos += to_copy;
        /* A short read: the caller asked for less than the extent holds. */
        if (pos < ext_end) break;
        if (path_next_item(&path, &idx) != 0) goto tail_hole;
    }

    open_files[fd].position = pos;
    return (int)(size - remaining);

tail_hole:
    /* No further extents: the rest of the file reads as zeroes. */
    {
        uint64_t hole = file_size - pos;
        uint32_t fill = (uint32_t)((hole < remaining) ? hole : remaining);
        memset(out, 0, fill);
        out += fill;
        remaining -= fill;
        pos += fill;
    }
    open_files[fd].position = pos;
    return (int)(size - remaining);
}

int btrfs_seek(int fd, uint64_t offset) {
    if (fd < 0 || fd >= BTRFS_MAX_OPEN_FILES) return -1;
    if (!open_files[fd].in_use) return -1;
    /* POSIX permits seeking past EOF; reads there return 0 and writes extend
     * the file (subject to the data path's size cap). */
    open_files[fd].position = offset;
    return 0;
}

int btrfs_stat(const char* path, btrfs_inode_item_t* stat) {
    if (!path || !stat || !btrfs_fs.mounted) return -1;

    uint64_t inode_num = 0;
    if (btrfs_resolve_path(path, &inode_num) != 0) return -1;
    return btrfs_read_inode(inode_num, stat);
}

int btrfs_readdir(const char* path) {
    if (!path || !btrfs_fs.mounted) return -1;

    uint64_t dir_inode = 0;
    if (btrfs_resolve_path(path, &dir_inode) != 0) return -1;

    btrfs_inode_item_t dir_ino;
    if (btrfs_read_inode(dir_inode, &dir_ino) != 0) return -1;
    if ((dir_ino.mode & 0xF000) != 0x4000) {
        serial_printf("[btrfs] %s is not a directory\n", path);
        return -1;
    }

    btrfs_key_t key = { .objectid = dir_inode, .type = BTRFS_DIR_ITEM, .offset = 0 };
    btrfs_path_t path_state;
    int idx = 0;
    if (btrfs_tree_search_ge(btrfs_fs.fs_root, &key, &path_state, &idx, &fs_leaf) != 0) {
        return -1;
    }

    int entries = 0;
    for (;;) {
        int n = btrfs_leaf_nritems(&fs_leaf);
        for (int i = (idx < 0 ? 0 : idx); i < n; i++) {
            btrfs_item_t ih;
            if (btrfs_leaf_get_item(&fs_leaf, i, &ih) != 0) break;
            if (ih.key.objectid != dir_inode) {
                serial_printf("[btrfs] readdir: %d entr%s\n", entries,
                              entries == 1 ? "y" : "ies");
                return 0;
            }
            if (ih.key.type != BTRFS_DIR_ITEM) continue;

            btrfs_dir_item_t* di =
                (btrfs_dir_item_t*)btrfs_leaf_item_ptr(&fs_leaf, &ih);
            if (!di || ih.size < sizeof(btrfs_dir_item_t) + di->name_len) continue;

            char name[256];
            size_t name_len = di->name_len;
            if (name_len > sizeof(name) - 1) name_len = sizeof(name) - 1;
            memcpy(name, (uint8_t*)di + sizeof(btrfs_dir_item_t), name_len);
            name[name_len] = '\0';

            serial_printf("[btrfs]  - %s (inode=%llu%s)\n", name,
                          (unsigned long long)di->location.objectid,
                          di->type == BTRFS_FT_DIR ? ", dir" : "");
            entries++;
        }
        if (btrfs_path_next_leaf(&path_state, &fs_leaf) != 0) break;
        idx = 0;
    }
    serial_printf("[btrfs] readdir: %d entr%s\n", entries, entries == 1 ? "y" : "ies");
    return 0;
}

int btrfs_readdir_entries(const char* path, void* output,
                          uint32_t capacity, uint32_t entry_size) {
    if (!path || !btrfs_fs.mounted || (!output && capacity) ||
        entry_size < sizeof(uint64_t) + sizeof(uint32_t) + 1) return -1;
    uint64_t dir_inode = 0;
    if (btrfs_resolve_path(path, &dir_inode) != 0) return -1;
    btrfs_inode_item_t dir_ino;
    if (btrfs_read_inode(dir_inode, &dir_ino) != 0 ||
        (dir_ino.mode & 0xF000) != 0x4000) return -1;

    btrfs_key_t key = { .objectid = dir_inode, .type = BTRFS_DIR_ITEM, .offset = 0 };
    btrfs_path_t path_state;
    int idx = 0;
    if (btrfs_tree_search_ge(btrfs_fs.fs_root, &key, &path_state, &idx,
                             &fs_leaf) != 0) return -1;
    uint32_t count = 0;
    for (;;) {
        int n = btrfs_leaf_nritems(&fs_leaf);
        for (int i = idx < 0 ? 0 : idx; i < n; i++) {
            btrfs_item_t ih;
            if (btrfs_leaf_get_item(&fs_leaf, i, &ih) != 0) break;
            if (ih.key.objectid != dir_inode) return (int)count;
            if (ih.key.type != BTRFS_DIR_ITEM) continue;
            btrfs_dir_item_t* di =
                (btrfs_dir_item_t*)btrfs_leaf_item_ptr(&fs_leaf, &ih);
            if (!di || ih.size < sizeof(*di) + di->name_len) continue;
            if (count == capacity) return -1;
            uint8_t* entry = (uint8_t*)output + (size_t)count * entry_size;
            memset(entry, 0, entry_size);
            uint64_t inode = di->location.objectid;
            uint32_t type = di->type == BTRFS_FT_DIR ? 0x4000 : 0x8000;
            memcpy(entry, &inode, sizeof(inode));
            memcpy(entry + sizeof(inode), &type, sizeof(type));
            size_t name_len = di->name_len;
            size_t name_capacity = entry_size - sizeof(inode) - sizeof(type);
            if (name_len >= name_capacity) name_len = name_capacity - 1;
            memcpy(entry + sizeof(uint64_t) + sizeof(uint32_t),
                   (uint8_t*)di + sizeof(*di), name_len);
            count++;
        }
        if (btrfs_path_next_leaf(&path_state, &fs_leaf) != 0) break;
        idx = 0;
    }
    return (int)count;
}

int btrfs_dup_file(int fd) {
    if (fd < 0 || fd >= BTRFS_MAX_OPEN_FILES) return -1;
    if (!open_files[fd].in_use) return -1;
    if (open_files[fd].refs < 1) open_files[fd].refs = 1;
    open_files[fd].refs++;
    return fd;
}

void btrfs_close_file(int fd) {
    if (fd >= 0 && fd < BTRFS_MAX_OPEN_FILES && open_files[fd].in_use) {
        if (open_files[fd].refs > 1) {
            open_files[fd].refs--;
        } else {
            open_files[fd].in_use = 0;
            open_files[fd].refs = 0;
        }
    }
}

/* File data writes and fsync live in btrfs_data.c (S3). */
