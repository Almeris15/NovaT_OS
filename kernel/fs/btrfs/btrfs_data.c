/*
 * NovaT_OS Btrfs S3 data path.
 *
 * A file write is a bounded read-modify-write: the current contents are read
 * back through the verified read path, the new bytes are merged in, and the
 * whole file is rewritten as freshly allocated 4 KiB data blocks. Every block
 * is journaled, hashed with BLAKE2b-256, and paired with an EXTENT_CSUM item;
 * the file's EXTENT_DATA items and INODE_ITEM are rebuilt in the same
 * transaction. Replacing the data frees the old blocks and prunes their
 * checksum items through the mutation engine.
 *
 * The journal commit point orders the data blocks, the checksum tree, the
 * filesystem tree, the root tree, the superblock and the allocator state. A
 * crash before it leaves the previous file intact; a crash after it is
 * replayed before the next mount. fsync/sync has nothing left to flush because
 * every write commits synchronously.
 */

#include <fs/btrfs.h>
#include <fs/btrfs_tree.h>
#include <fs/btrfs_journal.h>
#include <fs/btrfs_alloc.h>
#include <fs/btrfs_mutate.h>
#include <drivers/block.h>
#include <drivers/block_cache.h>
#include <drivers/serial.h>
#include <drivers/timer.h>
#include <fs/vfs.h>
#include <lib/string.h>
#include <crypto.h>

#define DATA_BLOCK_SIZE   BTRFS_SECTOR_SIZE
#define DATA_MAX_BYTES    (128u * 1024u)
#define DATA_MAX_BLOCKS   (DATA_MAX_BYTES / DATA_BLOCK_SIZE)
#define DATA_MAX_OLD_EXTENTS 64
#define DATA_MAX_CHANGES  (DATA_MAX_OLD_EXTENTS + DATA_MAX_BLOCKS + 8)
#define DATA_INODE_SIZE   160u

static uint8_t data_buf[DATA_MAX_BYTES];
static uint8_t data_block[DATA_BLOCK_SIZE];
static btrfs_change_t data_fs_changes[DATA_MAX_CHANGES];
static btrfs_change_t data_csum_changes[DATA_MAX_BLOCKS + 8];
static uint8_t data_extents[DATA_MAX_BLOCKS][sizeof(btrfs_extent_data_t)];
static uint8_t data_csums[DATA_MAX_BLOCKS][BTRFS_CSUM_SIZE];
static uint8_t data_inode_item[DATA_INODE_SIZE];
static btrfs_node_t data_leaf;

#if defined(BTRFS_DATA_TEST) && BTRFS_DATA_TEST
static int data_test_commit_apply = 1;

void btrfs_data_test_set_commit_apply(int apply) {
    data_test_commit_apply = apply;
}
#endif

#if defined(STORAGE_CRASH_TEST) && STORAGE_CRASH_TEST
static int data_crash_commit_mode = 1;

void btrfs_data_crash_set_commit_mode(int mode) {
    data_crash_commit_mode = mode;
}
#endif

/* Collect the inode item and every extent key for one inode. The filesystem
 * tree is ordered by objectid, so the walk can stop once it reaches a later
 * inode. */
static int collect_inode(uint64_t inode, uint8_t* inode_payload,
                         uint32_t* inode_size, btrfs_key_t* extent_keys,
                         uint32_t max_extents, uint32_t* extent_count) {
    btrfs_key_t first = { .objectid = inode, .type = 0, .offset = 0 };
    btrfs_path_t path;
    int idx = 0;
    if (btrfs_tree_search_ge(btrfs_fs.fs_root, &first, &path, &idx,
                             &data_leaf) != 0) {
        return -1;
    }

    *extent_count = 0;
    int have_inode = 0;

    for (;;) {
        int n = btrfs_leaf_nritems(&data_leaf);
        for (int i = idx; i < n; i++) {
            btrfs_item_t ih;
            if (btrfs_leaf_get_item(&data_leaf, i, &ih) != 0) return -1;
            if (ih.key.objectid != inode) {
                if (ih.key.objectid > inode) return have_inode ? 0 : -1;
                continue;
            }
            if (ih.key.type == BTRFS_INODE_ITEM) {
                if (ih.size < DATA_INODE_SIZE ||
                    ih.size > *inode_size) {
                    return -1;
                }
                void* payload = btrfs_leaf_item_ptr(&data_leaf, &ih);
                if (!payload) return -1;
                memcpy(inode_payload, payload, ih.size);
                *inode_size = ih.size;
                have_inode = 1;
            } else if (ih.key.type == BTRFS_EXTENT_DATA) {
                if (*extent_count >= max_extents) return -1;
                extent_keys[(*extent_count)++] = ih.key;
            }
        }
        if (btrfs_path_next_leaf(&path, &data_leaf) != 0) break;
        idx = 0;
    }
    return have_inode ? 0 : -1;
}

/* Rewrite one inode's data from `content`, replacing every old extent. */
static int data_rewrite_inode(uint64_t inode, const uint8_t* content,
                              uint64_t new_size) {
    if (!btrfs_fs.writable) return -1;
    if (new_size > DATA_MAX_BYTES) {
        serial_printf("[btrfs] write: file would exceed %u bytes\n",
                      DATA_MAX_BYTES);
        return -1;
    }

    uint32_t inode_size = DATA_INODE_SIZE;
    btrfs_key_t old_extents[DATA_MAX_OLD_EXTENTS];
    uint32_t old_count = 0;
    if (collect_inode(inode, data_inode_item, &inode_size, old_extents,
                      DATA_MAX_OLD_EXTENTS, &old_count) != 0) {
        serial_puts("[btrfs] write: inode item is missing\n");
        return -1;
    }

    uint64_t generation = btrfs_fs.generation + 1;
    uint32_t nblocks = (uint32_t)((new_size + DATA_BLOCK_SIZE - 1) /
                                  DATA_BLOCK_SIZE);
    if (nblocks > DATA_MAX_BLOCKS) return -1;

    if (btrfs_journal_begin() != 0) return -1;
    if (btrfs_alloc_snapshot() != 0) {
        btrfs_journal_abort();
        return -1;
    }

    int nfs = 0;
    int ncsum = 0;

    /* Remove the old extent keys first so a reused offset can be re-added. */
    for (uint32_t i = 0; i < old_count; i++) {
        data_fs_changes[nfs++] = (btrfs_change_t){
            .key = old_extents[i], .data = NULL, .size = 0, .remove = 1 };
    }

    for (uint32_t b = 0; b < nblocks; b++) {
        uint64_t logical = 0;
        if (btrfs_alloc_block(&logical) != 0) goto fail;

        uint32_t offset = b * DATA_BLOCK_SIZE;
        uint32_t chunk = (uint32_t)(new_size - offset);
        if (chunk > DATA_BLOCK_SIZE) chunk = DATA_BLOCK_SIZE;
        memcpy(data_block, content + offset, chunk);
        if (chunk < DATA_BLOCK_SIZE) {
            memset(data_block + chunk, 0, DATA_BLOCK_SIZE - chunk);
        }

        uint64_t physical = 0;
        if (btrfs_map_logical(logical, &physical) != 0) goto fail;
        if (btrfs_journal_add(physical, data_block, DATA_BLOCK_SIZE) != 0) {
            goto fail;
        }

        blake2b(data_csums[b], BTRFS_CSUM_SIZE, data_block, DATA_BLOCK_SIZE);
        data_csum_changes[ncsum++] = (btrfs_change_t){
            .key = { .objectid = logical, .type = BTRFS_EXTENT_CSUM,
                     .offset = DATA_BLOCK_SIZE },
            .data = data_csums[b], .size = BTRFS_CSUM_SIZE, .remove = 0 };

        btrfs_extent_data_t* ed = (btrfs_extent_data_t*)data_extents[b];
        memset(ed, 0, sizeof(*ed));
        ed->generation = generation;
        ed->ram_bytes = DATA_BLOCK_SIZE;
        ed->type = BTRFS_FILE_EXTENT_REG;
        ed->disk_bytenr = logical;
        ed->disk_num_bytes = DATA_BLOCK_SIZE;
        ed->offset = 0;
        ed->num_bytes = chunk;

        data_fs_changes[nfs++] = (btrfs_change_t){
            .key = { .objectid = inode, .type = BTRFS_EXTENT_DATA,
                     .offset = offset },
            .data = data_extents[b], .size = sizeof(*ed), .remove = 0 };
    }

    uint64_t value = generation;
    memcpy(data_inode_item + 0x00, &value, 8);  /* generation */
    memcpy(data_inode_item + 0x08, &value, 8);  /* transid */
    value = new_size;
    memcpy(data_inode_item + 0x10, &value, 8);  /* size */
    value = (uint64_t)nblocks * DATA_BLOCK_SIZE;
    memcpy(data_inode_item + 0x18, &value, 8);  /* nbytes */
    uint64_t now = timer_get_seconds();
    for (int off = 0x70; off <= 0x94; off += 12) {
        memcpy(data_inode_item + off, &now, 8);
    }
    data_fs_changes[nfs++] = (btrfs_change_t){
        .key = { .objectid = inode, .type = BTRFS_INODE_ITEM, .offset = 0 },
        .data = data_inode_item, .size = inode_size, .remove = 0 };

    int apply = 1;
#if defined(STORAGE_CRASH_TEST) && STORAGE_CRASH_TEST
    apply = data_crash_commit_mode;
#elif defined(BTRFS_DATA_TEST) && BTRFS_DATA_TEST
    apply = data_test_commit_apply;
#endif
    if (btrfs_mutate_commit(generation, data_fs_changes, nfs,
                            data_csum_changes, ncsum, inode, apply) != 0) {
        goto fail;
    }
    return 0;

fail:
    btrfs_journal_abort();
    btrfs_alloc_rollback();
    return -1;
}

int btrfs_write(int fd, const void* buffer, uint32_t size) {
    if (fd < 0 || fd >= BTRFS_MAX_OPEN_FILES) return -1;
    if (!open_files[fd].in_use) return -1;
    if (!btrfs_fs.mounted || !btrfs_fs.writable) {
        serial_puts("[btrfs] write rejected: filesystem is read-only\n");
        return -1;
    }
    if (size == 0) return 0;
    if (!buffer) return -1;

    uint64_t inode = open_files[fd].inode_num;
    uint64_t pos = open_files[fd].position;
    uint64_t old_size = open_files[fd].size;
    uint64_t end = pos + size;
    if (end < pos || end > DATA_MAX_BYTES) {
        serial_printf("[btrfs] write: file would exceed %u bytes\n",
                      DATA_MAX_BYTES);
        return -1;
    }

    memset(data_buf, 0, DATA_MAX_BYTES);
    if (old_size > 0) {
        uint64_t saved = open_files[fd].position;
        open_files[fd].position = 0;
        int n = btrfs_read(fd, data_buf, (uint32_t)old_size);
        open_files[fd].position = saved;
        if (n != (int)old_size) {
            serial_puts("[btrfs] write: failed to read existing data\n");
            return -1;
        }
    }

    memcpy(data_buf + pos, buffer, size);
    uint64_t new_size = end > old_size ? end : old_size;

    if (data_rewrite_inode(inode, data_buf, new_size) != 0) return -1;

    open_files[fd].size = new_size;
    open_files[fd].position = end;
    return (int)size;
}

int btrfs_truncate(const char* path, uint64_t size) {
    if (!path || !btrfs_fs.mounted || !btrfs_fs.writable) return -1;
    if (size > DATA_MAX_BYTES) {
        serial_printf("[btrfs] truncate: size %llu exceeds %u bytes\n",
                      (unsigned long long)size, DATA_MAX_BYTES);
        return -1;
    }

    uint64_t inode = 0;
    if (btrfs_resolve_path(path, &inode) != 0) return -1;
    btrfs_inode_item_t ino;
    if (btrfs_read_inode(inode, &ino) != 0) return -1;
    if ((ino.mode & 0xF000) == 0x4000) {
        serial_printf("[btrfs] truncate: %s is a directory\n", path);
        return -1;
    }

    memset(data_buf, 0, DATA_MAX_BYTES);
    uint64_t keep = ino.size < size ? ino.size : size;
    if (keep > 0) {
        int fd = btrfs_open(path);
        if (fd < 0) return -1;
        int n = btrfs_read(fd, data_buf, (uint32_t)keep);
        btrfs_close_file(fd);
        if (n != (int)keep) return -1;
    }

    return data_rewrite_inode(inode, data_buf, size);
}

int btrfs_sync(void) {
    /* Every write commits through the journal before it returns, so there is
     * no buffered data left to flush. */
    return 0;
}
