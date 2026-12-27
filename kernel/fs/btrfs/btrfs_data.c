/*
 * NovaT_OS Btrfs S3 data path.
 *
 * A file write is a bounded range read-modify-write. The write is split into
 * commits of at most DATA_CHUNK_BYTES of new data; each commit expands its
 * range over the file extents it touches, reads only that range back through
 * the verified read path, merges the new bytes, and writes the range as one
 * contiguous run. A run becomes one EXTENT_DATA item and one batched
 * EXTENT_CSUM item, which keeps large files (tested up to a persistent 12 MiB
 * file) inside the bounded path-copy and journal budgets.
 *
 * Replacing a range frees exactly the extents it overlaps (apply_changes()
 * releases their blocks and checksum ranges), so untouched extents of the file
 * are preserved. An append that continues the previous extent is folded into
 * it: the predecessor's data is read back and the whole merged range is
 * rewritten into the new run, which keeps sequential small writes compact
 * without leaving freed blocks referenced by the file.
 *
 * The journal commit point orders the data blocks, the checksum tree, the
 * filesystem tree, the root tree, the superblock and the allocator state. A
 * crash before it leaves the previous file intact; a crash after it is
 * replayed before the next mount. A write larger than one chunk is committed
 * chunk by chunk: after a crash the file holds a valid prefix (or a mix of old
 * and new committed ranges), never torn data.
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
#define DATA_MAX_BYTES    (16u * 1024u * 1024u)
/* New bytes committed per transaction. Two data blocks are held back from the
 * journal budget for the CoW filesystem/checksum path updates, the root tree,
 * the extent tree, the superblock and the allocator state. */
#define DATA_CHUNK_BYTES  (64u * 1024u)
/* An expanded range is one chunk plus at most one old extent on either side. */
#define DATA_RMW_BYTES    (192u * 1024u)
#define DATA_EXTENT_MAX   (128u * 1024u)
#define DATA_MAX_EXTENTS  256
#define DATA_MAX_CHANGES  (DATA_MAX_EXTENTS + 2)
#define DATA_TRUNC_BATCH  16
#define DATA_INODE_SIZE   160u

typedef struct {
    btrfs_key_t key;        /* objectid = inode, offset = file offset */
    uint64_t disk_bytenr;
    uint64_t disk_num_bytes;
    uint64_t disk_offset;
    uint64_t num_bytes;
    uint8_t type;
} data_extent_t;

static uint8_t data_rmw[DATA_RMW_BYTES];
static btrfs_change_t data_fs_changes[DATA_MAX_CHANGES];
static btrfs_change_t data_csum_change;
static uint8_t data_csums[(DATA_RMW_BYTES / DATA_BLOCK_SIZE) * BTRFS_CSUM_SIZE];
static uint8_t data_extent_item[sizeof(btrfs_extent_data_t)];
static data_extent_t data_extents[DATA_MAX_EXTENTS];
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
static int data_crash_target_chunk = 0;
static int data_crash_chunks_seen = 0;

void btrfs_data_crash_set_commit_mode(int mode) {
    data_crash_commit_mode = mode;
    data_crash_target_chunk = 0;
    data_crash_chunks_seen = 0;
}

/* Select which 64 KiB chunk of a multi-chunk write receives the crash commit
 * mode (1-based); earlier chunks commit normally. */
void btrfs_data_crash_set_chunk(int chunk) {
    data_crash_target_chunk = chunk < 1 ? 1 : chunk;
    data_crash_chunks_seen = 0;
}
#endif

static int data_commit_mode(void) {
#if defined(STORAGE_CRASH_TEST) && STORAGE_CRASH_TEST
    return data_crash_commit_mode;
#elif defined(BTRFS_DATA_TEST) && BTRFS_DATA_TEST
    return data_test_commit_apply;
#else
    return 1;
#endif
}

/* Collect the inode item and every extent of one inode. The filesystem tree is
 * ordered by objectid, so the walk stops once it reaches a later inode. */
static int collect_inode(uint64_t inode, uint8_t* inode_payload,
                         uint32_t* inode_size, data_extent_t* extents,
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
    uint32_t capacity = *inode_size;
    *inode_size = 0;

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
                if (ih.size < DATA_INODE_SIZE || ih.size > capacity) return -1;
                void* payload = btrfs_leaf_item_ptr(&data_leaf, &ih);
                if (!payload) return -1;
                memcpy(inode_payload, payload, ih.size);
                *inode_size = ih.size;
                have_inode = 1;
            } else if (ih.key.type == BTRFS_EXTENT_DATA) {
                if (ih.size < sizeof(btrfs_extent_data_t)) return -1;
                if (*extent_count >= max_extents) {
                    serial_printf("[btrfs] write: inode %llu has more than %u "
                                  "extents\n",
                                  (unsigned long long)inode, max_extents);
                    return -1;
                }
                const btrfs_extent_data_t* ed =
                    (const btrfs_extent_data_t*)btrfs_leaf_item_ptr(&data_leaf,
                                                                    &ih);
                if (!ed) return -1;
                data_extent_t* extent = &extents[(*extent_count)++];
                memset(extent, 0, sizeof(*extent));
                extent->key = ih.key;
                extent->type = ed->type;
                extent->disk_bytenr = ed->disk_bytenr;
                extent->disk_num_bytes = ed->disk_num_bytes;
                extent->disk_offset = ed->offset;
                extent->num_bytes =
                    (ed->type == BTRFS_FILE_EXTENT_INLINE)
                        ? ed->ram_bytes
                        : ed->num_bytes;
            }
        }
        if (btrfs_path_next_leaf(&path, &data_leaf) != 0) break;
        idx = 0;
    }
    return have_inode ? 0 : -1;
}

/* Grow a write range so every extent that intersects it is fully covered.
 * Extents are never split: a partial overwrite rewrites the whole extent. */
static int expand_covered(const data_extent_t* extents, uint32_t count,
                          uint64_t* start, uint64_t* end) {
    for (uint32_t pass = 0; pass < DATA_MAX_EXTENTS; pass++) {
        int changed = 0;
        for (uint32_t i = 0; i < count; i++) {
            uint64_t ext_start = extents[i].key.offset;
            uint64_t ext_end = ext_start + extents[i].num_bytes;
            if (ext_end <= *start || ext_start >= *end) continue;
            if (ext_start < *start) {
                *start = ext_start;
                changed = 1;
            }
            if (ext_end > *end) {
                *end = ext_end;
                changed = 1;
            }
        }
        if (!changed) {
            return (*end - *start) <= DATA_RMW_BYTES ? 0 : -1;
        }
        if (*end - *start > DATA_RMW_BYTES) return -1;
    }
    return -1;
}

/* Commit one range as a single contiguous run. `data` holds covered_len bytes
 * for [covered_start, covered_start + covered_len); the file extent describes
 * `num_bytes` of them (the tail of the last block may be padding). */
static int data_commit_range(uint64_t inode, uint8_t* inode_payload,
                             uint32_t inode_size, uint64_t file_size,
                             uint64_t nbytes, uint64_t covered_start,
                             uint32_t covered_len, uint32_t num_bytes,
                             const data_extent_t* extents,
                             uint32_t extent_count, const uint8_t* data,
                             int apply) {
    if (!btrfs_fs.writable) return -1;
    if (covered_len == 0 || covered_len > DATA_RMW_BYTES ||
        (covered_len % DATA_BLOCK_SIZE) != 0 || num_bytes == 0 ||
        num_bytes > covered_len) {
        return -1;
    }

    uint64_t generation = btrfs_fs.generation + 1;
    if (btrfs_journal_begin() != 0) return -1;
    if (btrfs_alloc_snapshot() != 0) {
        btrfs_journal_abort();
        return -1;
    }

    uint32_t run_blocks = covered_len / DATA_BLOCK_SIZE;
    uint64_t run_start = 0;
    if (btrfs_alloc_run(run_blocks, &run_start) != 0) goto fail;

    for (uint32_t b = 0; b < run_blocks; b++) {
        uint64_t logical = run_start + (uint64_t)b * DATA_BLOCK_SIZE;
        uint64_t physical = 0;
        if (btrfs_map_logical(logical, &physical) != 0) goto fail;
        if (btrfs_journal_add(physical, data + b * DATA_BLOCK_SIZE,
                              DATA_BLOCK_SIZE) != 0) {
            goto fail;
        }
        blake2b(data_csums + b * BTRFS_CSUM_SIZE, BTRFS_CSUM_SIZE,
                data + b * DATA_BLOCK_SIZE, DATA_BLOCK_SIZE);
    }

    data_csum_change = (btrfs_change_t){
        .key = { .objectid = run_start, .type = BTRFS_EXTENT_CSUM,
                 .offset = covered_len },
        .data = data_csums,
        .size = run_blocks * BTRFS_CSUM_SIZE,
        .remove = 0
    };

    int nfs = 0;

    /* Release every extent that the new range replaces. apply_changes() frees
     * their data blocks and checksum ranges. */
    for (uint32_t i = 0; i < extent_count; i++) {
        uint64_t ext_start = extents[i].key.offset;
        uint64_t ext_end = ext_start + extents[i].num_bytes;
        if (ext_end <= covered_start || ext_start >= covered_start + covered_len) {
            continue;
        }
        if (nfs >= DATA_MAX_CHANGES) goto fail;
        data_fs_changes[nfs++] = (btrfs_change_t){
            .key = extents[i].key, .data = NULL, .size = 0, .remove = 1 };
    }

    /* A merged extent is a fresh run that covers the predecessor's file range
     * as well, so the extent itself always describes the new allocation. */
    btrfs_extent_data_t* ed = (btrfs_extent_data_t*)data_extent_item;
    memset(ed, 0, sizeof(*ed));
    ed->generation = generation;
    ed->type = BTRFS_FILE_EXTENT_REG;
    ed->offset = 0;
    ed->disk_bytenr = run_start;
    ed->disk_num_bytes = covered_len;
    ed->num_bytes = num_bytes;
    ed->ram_bytes = covered_len;

    if (nfs >= DATA_MAX_CHANGES) goto fail;
    data_fs_changes[nfs++] = (btrfs_change_t){
        .key = { .objectid = inode, .type = BTRFS_EXTENT_DATA,
                 .offset = covered_start },
        .data = data_extent_item, .size = sizeof(*ed), .remove = 0 };

    uint64_t value = generation;
    memcpy(inode_payload + 0x00, &value, 8);  /* generation */
    memcpy(inode_payload + 0x08, &value, 8);  /* transid */
    value = file_size;
    memcpy(inode_payload + 0x10, &value, 8);  /* size */
    value = nbytes;
    memcpy(inode_payload + 0x18, &value, 8);  /* nbytes */
    uint64_t now = timer_get_seconds();
    for (int off = 0x70; off <= 0x94; off += 12) {
        memcpy(inode_payload + off, &now, 8);
    }
    if (nfs >= DATA_MAX_CHANGES) goto fail;
    data_fs_changes[nfs++] = (btrfs_change_t){
        .key = { .objectid = inode, .type = BTRFS_INODE_ITEM, .offset = 0 },
        .data = inode_payload, .size = inode_size, .remove = 0 };

    if (btrfs_mutate_commit(generation, data_fs_changes, nfs,
                            &data_csum_change, 1, 0, apply) != 0) {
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
    uint64_t end = pos + size;
    if (end < pos || end > DATA_MAX_BYTES) {
        serial_printf("[btrfs] write: file would exceed %u bytes\n",
                      DATA_MAX_BYTES);
        return -1;
    }

    int apply = data_commit_mode();
#if defined(STORAGE_CRASH_TEST) && STORAGE_CRASH_TEST
    if (apply != 1 && data_crash_target_chunk == 0 &&
        (end - pos) > DATA_CHUNK_BYTES) {
        serial_puts("[btrfs] write: a staged write must fit one chunk\n");
        return -1;
    }
#endif

    uint32_t done = 0;
    while (done < size) {
        uint32_t inode_size = DATA_INODE_SIZE;
        uint32_t extent_count = 0;
        if (collect_inode(inode, data_inode_item, &inode_size, data_extents,
                          DATA_MAX_EXTENTS, &extent_count) != 0) {
            serial_puts("[btrfs] write: inode item is missing\n");
            return -1;
        }

        uint64_t nbytes = 0;
        memcpy(&nbytes, data_inode_item + 0x18, 8);

        uint64_t wpos = pos + done;
        uint64_t wend = pos + size;
        if (wend - wpos > DATA_CHUNK_BYTES) wend = wpos + DATA_CHUNK_BYTES;

        uint64_t current_size = open_files[fd].size;
        uint64_t covered_start = wpos & ~(uint64_t)(DATA_BLOCK_SIZE - 1);
        uint64_t covered_end =
            (wend + DATA_BLOCK_SIZE - 1) & ~(uint64_t)(DATA_BLOCK_SIZE - 1);
        if (expand_covered(data_extents, extent_count, &covered_start,
                           &covered_end) != 0) {
            serial_puts("[btrfs] write: extent range is too large\n");
            return -1;
        }

        /* Fold a predecessor into this write when the write starts exactly at
         * its end. The merged file range is rewritten into a fresh run, so the
         * old extent's blocks and checksums are released safely. */
        if (covered_end - covered_start <= DATA_EXTENT_MAX) {
            for (uint32_t i = 0; i < extent_count; i++) {
                const data_extent_t* e = &data_extents[i];
                if (e->type != BTRFS_FILE_EXTENT_REG || e->disk_bytenr == 0) {
                    continue;
                }
                if (e->num_bytes != e->disk_num_bytes) continue;
                if (e->key.offset + e->num_bytes != covered_start) continue;
                if (covered_end - e->key.offset > DATA_EXTENT_MAX) continue;
                covered_start = e->key.offset;
                break;
            }
        }

        uint32_t covered_len = (uint32_t)(covered_end - covered_start);
        if (covered_len > DATA_RMW_BYTES) {
            serial_puts("[btrfs] write: merged range is too large\n");
            return -1;
        }
        memset(data_rmw, 0, covered_len);

        uint64_t old_end = covered_end < current_size ? covered_end
                                                      : current_size;
        if (old_end > covered_start) {
            uint64_t saved = open_files[fd].position;
            open_files[fd].position = covered_start;
            int n = btrfs_read(fd, data_rmw, (uint32_t)(old_end - covered_start));
            open_files[fd].position = saved;
            if (n != (int)(old_end - covered_start)) {
                serial_puts("[btrfs] write: failed to read existing data\n");
                return -1;
            }
        }
        memcpy(data_rmw + (wpos - covered_start), (const uint8_t*)buffer + done,
               (uint32_t)(wend - wpos));

        uint64_t chunk_size = current_size > wend ? current_size : wend;
        uint64_t num_end = covered_end < chunk_size ? covered_end : chunk_size;
        uint32_t num_bytes = (uint32_t)(num_end - covered_start);
        if (num_bytes == 0) return -1;
        if (chunk_size > nbytes) nbytes = chunk_size;

        int chunk_apply = apply;
#if defined(STORAGE_CRASH_TEST) && STORAGE_CRASH_TEST
        if (apply != 1 && data_crash_target_chunk > 0) {
            data_crash_chunks_seen++;
            if (data_crash_chunks_seen < data_crash_target_chunk) {
                chunk_apply = 1;
            }
        }
#endif
        if (data_commit_range(inode, data_inode_item, inode_size, chunk_size,
                              nbytes, covered_start, covered_len, num_bytes,
                              data_extents, extent_count, data_rmw,
                              chunk_apply) != 0) {
            return -1;
        }

        open_files[fd].size = chunk_size;
        done += (uint32_t)(wend - wpos);
        if (chunk_apply != 1) break;
    }

    open_files[fd].position = end;
    return (int)size;
}

/* Commit an inode item change only: used to grow a file (the new range reads
 * as a hole) and to finalize a truncation that ends on an extent boundary. */
static int truncate_update_inode(uint64_t inode, uint64_t size) {
    uint32_t inode_size = DATA_INODE_SIZE;
    uint32_t extent_count = 0;
    if (collect_inode(inode, data_inode_item, &inode_size, data_extents,
                      DATA_MAX_EXTENTS, &extent_count) != 0) {
        return -1;
    }

    uint64_t generation = btrfs_fs.generation + 1;
    uint64_t value = generation;
    memcpy(data_inode_item + 0x00, &value, 8);
    memcpy(data_inode_item + 0x08, &value, 8);
    value = size;
    memcpy(data_inode_item + 0x10, &value, 8);
    uint64_t nbytes = 0;
    memcpy(&nbytes, data_inode_item + 0x18, 8);
    if (size < nbytes) {
        nbytes = (size + DATA_BLOCK_SIZE - 1) &
                 ~(uint64_t)(DATA_BLOCK_SIZE - 1);
        memcpy(data_inode_item + 0x18, &nbytes, 8);
    }
    uint64_t now = timer_get_seconds();
    for (int off = 0x70; off <= 0x94; off += 12) {
        memcpy(data_inode_item + off, &now, 8);
    }

    if (btrfs_journal_begin() != 0) return -1;
    if (btrfs_alloc_snapshot() != 0) {
        btrfs_journal_abort();
        return -1;
    }

    btrfs_change_t change = {
        .key = { .objectid = inode, .type = BTRFS_INODE_ITEM, .offset = 0 },
        .data = data_inode_item, .size = inode_size, .remove = 0 };

    if (btrfs_mutate_commit(generation, &change, 1, NULL, 0, 0, 1) != 0) {
        btrfs_journal_abort();
        btrfs_alloc_rollback();
        return -1;
    }
    return 0;
}

/* Read [start, start+length) of an open file without disturbing its saved
 * position. */
static int read_file_range(int fd, uint64_t start, uint8_t* out,
                           uint32_t length) {
    uint64_t saved = open_files[fd].position;
    open_files[fd].position = start;
    int n = btrfs_read(fd, out, length);
    open_files[fd].position = saved;
    return n == (int)length ? 0 : -1;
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
    if (size == ino.size) return 0;

    /* Growing only moves the size: the new range is an implicit hole. */
    if (size > ino.size) return truncate_update_inode(inode, size);

    /* Release whole extents beyond the new size in bounded batches so a large
     * truncation stays inside the change and checksum-range budgets. */
    for (;;) {
        uint32_t inode_size = DATA_INODE_SIZE;
        uint32_t extent_count = 0;
        if (collect_inode(inode, data_inode_item, &inode_size, data_extents,
                          DATA_MAX_EXTENTS, &extent_count) != 0) {
            return -1;
        }

        uint32_t beyond = 0;
        for (uint32_t i = 0; i < extent_count; i++) {
            if (data_extents[i].key.offset >= size) beyond++;
        }
        if (beyond == 0) break;

        int nfs = 0;
        for (uint32_t i = 0; i < extent_count && nfs < DATA_TRUNC_BATCH; i++) {
            if (data_extents[i].key.offset < size) continue;
            data_fs_changes[nfs++] = (btrfs_change_t){
                .key = data_extents[i].key, .data = NULL, .size = 0,
                .remove = 1 };
        }

        uint64_t generation = btrfs_fs.generation + 1;
        if (btrfs_journal_begin() != 0) return -1;
        if (btrfs_alloc_snapshot() != 0) {
            btrfs_journal_abort();
            return -1;
        }
        if (btrfs_mutate_commit(generation, data_fs_changes, nfs, NULL, 0, 0,
                                1) != 0) {
            btrfs_journal_abort();
            btrfs_alloc_rollback();
            return -1;
        }
    }

    /* If the new end falls inside an extent, rewrite that extent with only the
     * kept prefix. The old extent is released by the removal change. */
    uint32_t inode_size = DATA_INODE_SIZE;
    uint32_t extent_count = 0;
    if (collect_inode(inode, data_inode_item, &inode_size, data_extents,
                      DATA_MAX_EXTENTS, &extent_count) != 0) {
        return -1;
    }

    const data_extent_t* boundary = NULL;
    for (uint32_t i = 0; i < extent_count; i++) {
        uint64_t ext_start = data_extents[i].key.offset;
        uint64_t ext_end = ext_start + data_extents[i].num_bytes;
        if (ext_start < size && size < ext_end) {
            boundary = &data_extents[i];
            break;
        }
    }

    uint64_t nbytes = 0;
    memcpy(&nbytes, data_inode_item + 0x18, 8);
    if (size < nbytes) {
        nbytes = (size + DATA_BLOCK_SIZE - 1) &
                 ~(uint64_t)(DATA_BLOCK_SIZE - 1);
    }

    if (!boundary) {
        return truncate_update_inode(inode, size);
    }

    uint64_t ext_start = boundary->key.offset;
    uint64_t keep = size - ext_start;
    uint32_t run_blocks =
        (uint32_t)((keep + DATA_BLOCK_SIZE - 1) / DATA_BLOCK_SIZE);
    if (run_blocks == 0 ||
        run_blocks * DATA_BLOCK_SIZE > DATA_RMW_BYTES) {
        serial_puts("[btrfs] truncate: boundary extent is too large\n");
        return -1;
    }

    uint32_t covered_len = run_blocks * DATA_BLOCK_SIZE;
    memset(data_rmw, 0, covered_len);
    int fd = btrfs_open(path);
    if (fd < 0) return -1;
    int read_rc = read_file_range(fd, ext_start, data_rmw, (uint32_t)keep);
    btrfs_close_file(fd);
    if (read_rc != 0) {
        serial_puts("[btrfs] truncate: failed to read the kept prefix\n");
        return -1;
    }

    if (data_commit_range(inode, data_inode_item, inode_size, size, nbytes,
                          ext_start, covered_len, (uint32_t)keep, data_extents,
                          extent_count, data_rmw, 1) != 0) {
        return -1;
    }
    return 0;
}

int btrfs_sync(void) {
    /* Every write commits through the journal before it returns, so there is
     * no buffered data left to flush. */
    return 0;
}
