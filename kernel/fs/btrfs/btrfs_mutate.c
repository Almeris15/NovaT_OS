/*
 * NovaT_OS Btrfs S2/A2b high-level namespace mutations.
 *
 * The low-level transaction engine lives in btrfs_commit.c and applies item
 * changes with path-copy B-tree updates (btrfs_pathcopy.c). This file only
 * resolves paths, reads the few payloads it needs with direct B-tree lookups,
 * and builds the bounded change lists for chmod/create/unlink/rmdir/rename.
 * None of these operations collects or rebuilds the whole filesystem tree.
 */

#include <fs/btrfs.h>
#include <fs/btrfs_tree.h>
#include <fs/btrfs_journal.h>
#include <fs/btrfs_alloc.h>
#include <fs/btrfs_mutate.h>
#include <drivers/serial.h>
#include <drivers/timer.h>
#include <fs/vfs.h>
#include <lib/string.h>

#define MUT_MAX_NAME   255
#define MUT_MAX_CHANGES 16

static btrfs_node_t mut_leaf;
static btrfs_node_t mut_scan_leaf;

/* ------------------------------------------------------------------ */
/* Small helpers                                                       */
/* ------------------------------------------------------------------ */

static uint32_t crc32c_bytes(uint32_t crc, const void* data, size_t len) {
    const uint8_t* p = (const uint8_t*)data;
    while (len--) {
        crc ^= *p++;
        for (int i = 0; i < 8; i++) {
            crc = (crc >> 1) ^ (0x82F63B78u & (uint32_t)(-(int32_t)(crc & 1u)));
        }
    }
    return crc;
}

static uint32_t crc32c_name(const char* name) {
    /* Matches the fixture generator and btrfs: crc32c with initial ~1 and no
     * final inversion. */
    return crc32c_bytes(0xFFFFFFFEu, name, strlen(name));
}

static int split_parent(const char* path, char* parent, size_t parent_size,
                        char* name, size_t name_size) {
    if (!path || !parent || !name) return -1;
    const char* mount = btrfs_fs.mount_path;
    size_t mount_len = strlen(mount);
    if (strncmp(path, mount, mount_len) != 0) return -1;

    const char* p = path + mount_len;
    if (*p != '/') return -1;

    const char* last = NULL;
    for (const char* q = p; *q; q++) {
        if (*q == '/') last = q;
    }
    if (!last) return -1;

    size_t name_len = strlen(last + 1);
    if (name_len == 0 || name_len > MUT_MAX_NAME) return -1;
    if (strcmp(last + 1, ".") == 0 || strcmp(last + 1, "..") == 0) return -1;

    size_t parent_len = (size_t)(last - path);
    if (parent_len >= parent_size || name_len >= name_size) return -1;
    if (parent_len == 0) {
        if (mount_len >= parent_size) return -1;
        memcpy(parent, mount, mount_len);
        parent[mount_len] = '\0';
    } else {
        memcpy(parent, path, parent_len);
        parent[parent_len] = '\0';
    }
    memcpy(name, last + 1, name_len + 1);
    return 0;
}

static int make_inode_item(uint8_t* buf, uint32_t capacity, uint64_t generation,
                           uint64_t size, uint32_t mode, uint32_t nlink) {
    if (capacity < 160) return -1;
    memset(buf, 0, 160);
    memcpy(buf + 0x00, &generation, 8);   /* generation */
    memcpy(buf + 0x08, &generation, 8);   /* transid */
    memcpy(buf + 0x10, &size, 8);         /* size */
    memcpy(buf + 0x18, &size, 8);         /* nbytes */
    memcpy(buf + 0x28, &nlink, 4);        /* nlink */
    memcpy(buf + 0x34, &mode, 4);         /* mode */

    uint64_t now = timer_get_seconds();
    for (int off = 0x70; off <= 0x94; off += 12) {
        memcpy(buf + off, &now, 8);
    }
    return 0;
}

static int make_dir_item(uint8_t* buf, uint32_t capacity, uint64_t child_ino,
                         const char* name, uint8_t type, uint64_t generation,
                         uint32_t* size_out) {
    size_t name_len = strlen(name);
    uint32_t total = (uint32_t)sizeof(btrfs_dir_item_t) + (uint32_t)name_len;
    if (name_len > MUT_MAX_NAME || total > capacity) return -1;

    memset(buf, 0, total);
    btrfs_dir_item_t* item = (btrfs_dir_item_t*)buf;
    item->location.objectid = child_ino;
    item->location.type = BTRFS_INODE_ITEM;
    item->location.offset = 0;
    item->transid = generation;
    item->data_len = 0;
    item->name_len = (uint16_t)name_len;
    item->type = type;
    memcpy(buf + sizeof(btrfs_dir_item_t), name, name_len);
    *size_out = total;
    return 0;
}

static int make_inode_ref(uint8_t* buf, uint32_t capacity, uint64_t index,
                          const char* name, uint32_t* size_out) {
    size_t name_len = strlen(name);
    uint32_t total = 8 + 2 + (uint32_t)name_len;
    if (name_len > MUT_MAX_NAME || total > capacity) return -1;

    memset(buf, 0, total);
    memcpy(buf, &index, 8);
    uint16_t len16 = (uint16_t)name_len;
    memcpy(buf + 8, &len16, 2);
    memcpy(buf + 10, name, name_len);
    *size_out = total;
    return 0;
}

/* ------------------------------------------------------------------ */
/* Direct B-tree lookups (no whole-tree collection)                    */
/* ------------------------------------------------------------------ */

static int lookup_fs_copy(const btrfs_key_t* key, uint8_t* out, uint32_t cap,
                          uint32_t* size_out) {
    void* payload = NULL;
    uint32_t size = 0;
    if (btrfs_lookup_item(btrfs_fs.fs_root, key, &mut_leaf, NULL, &payload,
                          &size) != 0) {
        return -1;
    }
    if (size > cap) return -1;
    memcpy(out, payload, size);
    *size_out = size;
    return 0;
}

static int find_inode_payload(uint64_t inode, uint8_t* out, uint32_t* size_out) {
    btrfs_key_t key = { .objectid = inode, .type = BTRFS_INODE_ITEM,
                        .offset = 0 };
    return lookup_fs_copy(&key, out, *size_out, size_out);
}

/* Locate the DIR_INDEX key for `name` inside one directory. Only that
 * directory's index range is walked; the rest of the tree is untouched. */
static int find_dir_index_key(uint64_t dir_inode, const char* name,
                              btrfs_key_t* key_out) {
    size_t name_len = strlen(name);
    btrfs_key_t first = { .objectid = dir_inode, .type = BTRFS_DIR_INDEX,
                          .offset = 0 };
    btrfs_path_t path;
    int idx = 0;
    if (btrfs_tree_search_ge(btrfs_fs.fs_root, &first, &path, &idx,
                             &mut_scan_leaf) != 0) {
        return -1;
    }

    for (;;) {
        int n = btrfs_leaf_nritems(&mut_scan_leaf);
        for (int i = idx; i < n; i++) {
            btrfs_item_t ih;
            if (btrfs_leaf_get_item(&mut_scan_leaf, i, &ih) != 0) return -1;
            if (ih.key.objectid > dir_inode ||
                (ih.key.objectid == dir_inode &&
                 ih.key.type > BTRFS_DIR_INDEX)) {
                return -1;
            }
            if (ih.key.objectid != dir_inode ||
                ih.key.type != BTRFS_DIR_INDEX) {
                continue;
            }
            if (ih.size < sizeof(btrfs_dir_item_t)) continue;
            const btrfs_dir_item_t* item =
                (const btrfs_dir_item_t*)btrfs_leaf_item_ptr(&mut_scan_leaf,
                                                             &ih);
            if (!item) continue;
            if (item->name_len != name_len) continue;
            if (ih.size < sizeof(btrfs_dir_item_t) + name_len) continue;
            const uint8_t* entry_name =
                (const uint8_t*)item + sizeof(btrfs_dir_item_t);
            if (memcmp(entry_name, name, name_len) == 0) {
                *key_out = ih.key;
                return 0;
            }
        }
        if (btrfs_path_next_leaf(&path, &mut_scan_leaf) != 0) return -1;
        idx = 0;
    }
}

static int directory_is_empty(uint64_t dir_inode) {
    btrfs_key_t first = { .objectid = dir_inode, .type = BTRFS_DIR_ITEM,
                          .offset = 0 };
    btrfs_path_t path;
    int idx = 0;
    if (btrfs_tree_search_ge(btrfs_fs.fs_root, &first, &path, &idx,
                             &mut_scan_leaf) != 0) {
        return 0;
    }
    if (idx >= btrfs_leaf_nritems(&mut_scan_leaf)) {
        if (btrfs_path_next_leaf(&path, &mut_scan_leaf) != 0) return 1;
        idx = 0;
    }
    if (idx >= btrfs_leaf_nritems(&mut_scan_leaf)) return 1;
    btrfs_item_t ih;
    if (btrfs_leaf_get_item(&mut_scan_leaf, idx, &ih) != 0) return 0;
    if (ih.key.objectid == dir_inode && ih.key.type == BTRFS_DIR_ITEM) return 0;
    return 1;
}

/* ------------------------------------------------------------------ */
/* High-level operations                                               */
/* ------------------------------------------------------------------ */

int btrfs_chmod(const char* path, uint32_t permissions) {
    if (!btrfs_fs.mounted || !btrfs_fs.writable || !path ||
        (permissions & ~0777u)) return -1;
    uint64_t inode = 0;
    if (btrfs_resolve_path(path, &inode) != 0) return -1;
    if (btrfs_journal_begin() != 0) return -1;
    if (btrfs_alloc_snapshot() != 0) {
        btrfs_journal_abort();
        return -1;
    }

    uint8_t payload[256];
    uint32_t payload_size = sizeof(payload);
    if (find_inode_payload(inode, payload, &payload_size) != 0 ||
        payload_size < 0x38) {
        btrfs_journal_abort();
        btrfs_alloc_rollback();
        return -1;
    }

    uint64_t generation = btrfs_fs.generation + 1;
    uint32_t mode = 0;
    memcpy(&mode, payload + 0x34, sizeof(mode));
    mode = (mode & ~0777u) | permissions;
    memcpy(payload + 0x08, &generation, sizeof(generation));
    memcpy(payload + 0x34, &mode, sizeof(mode));
    btrfs_change_t change = {
        { inode, BTRFS_INODE_ITEM, 0 }, payload, payload_size, 0
    };
    if (btrfs_mutate_commit(generation, &change, 1, NULL, 0, 0, 1) != 0) {
        btrfs_journal_abort();
        btrfs_alloc_rollback();
        return -1;
    }
    serial_printf("[btrfs] chmod: %s mode=%x\n", path, permissions);
    return 0;
}

int btrfs_create(const char* path, uint32_t mode) {
    if (!btrfs_fs.mounted || !btrfs_fs.writable || !path) return -1;
    if ((mode & 0xF000) == 0) mode |= VFS_TYPE_FILE;

    char parent[256];
    char name[256];
    if (split_parent(path, parent, sizeof(parent), name, sizeof(name)) != 0) {
        return -1;
    }

    uint64_t parent_ino = 0;
    if (btrfs_resolve_path(parent, &parent_ino) != 0) return -1;

    uint64_t existing = 0;
    if (btrfs_dir_lookup(parent_ino, name, &existing, &mut_leaf) == 0) {
        serial_printf("[btrfs] create: %s already exists\n", path);
        return -1;
    }

    if (btrfs_journal_begin() != 0) return -1;
    if (btrfs_alloc_snapshot() != 0) {
        btrfs_journal_abort();
        return -1;
    }

    uint64_t generation = btrfs_fs.generation + 1;
    uint64_t inode = btrfs_alloc_next_inode();
    uint64_t index = btrfs_alloc_next_dir_index();
    int is_dir = ((mode & 0xF000) == VFS_TYPE_DIR);

    uint8_t inode_buf[160];
    uint8_t dir_buf[512];
    uint8_t ref_buf[512];
    uint8_t parent_buf[256];
    uint32_t dir_size = 0;
    uint32_t ref_size = 0;
    uint32_t parent_size = sizeof(parent_buf);

    if (make_inode_item(inode_buf, sizeof(inode_buf), generation, 0, mode,
                        is_dir ? 2 : 1) != 0 ||
        make_dir_item(dir_buf, sizeof(dir_buf), inode, name,
                      is_dir ? BTRFS_FT_DIR : BTRFS_FT_REG_FILE, generation,
                      &dir_size) != 0 ||
        make_inode_ref(ref_buf, sizeof(ref_buf), index, name, &ref_size) != 0) {
        btrfs_journal_abort();
        btrfs_alloc_rollback();
        return -1;
    }

    if (find_inode_payload(parent_ino, parent_buf, &parent_size) != 0) {
        btrfs_journal_abort();
        btrfs_alloc_rollback();
        return -1;
    }
    memcpy(parent_buf + 0x08, &generation, 8);  /* transid */
    memcpy(parent_buf + 0x48, &index, 8);       /* sequence */
    if (is_dir) {
        uint32_t nlink = 0;
        memcpy(&nlink, parent_buf + 0x28, 4);
        nlink++;
        memcpy(parent_buf + 0x28, &nlink, 4);
    }

    btrfs_change_t changes[MUT_MAX_CHANGES];
    int nc = 0;
    changes[nc++] = (btrfs_change_t){ { inode, BTRFS_INODE_ITEM, 0 },
                                      inode_buf, sizeof(inode_buf), 0 };
    changes[nc++] = (btrfs_change_t){ { parent_ino, BTRFS_DIR_ITEM,
                                        crc32c_name(name) },
                                      dir_buf, dir_size, 0 };
    changes[nc++] = (btrfs_change_t){ { parent_ino, BTRFS_DIR_INDEX, index },
                                      dir_buf, dir_size, 0 };
    changes[nc++] = (btrfs_change_t){ { inode, BTRFS_INODE_REF, parent_ino },
                                      ref_buf, ref_size, 0 };
    changes[nc++] = (btrfs_change_t){ { parent_ino, BTRFS_INODE_ITEM, 0 },
                                      parent_buf, parent_size, 0 };

    if (btrfs_mutate_commit(generation, changes, nc, NULL, 0, 0, 1) != 0) {
        btrfs_journal_abort();
        btrfs_alloc_rollback();
        return -1;
    }
    serial_printf("[btrfs] create: %s inode=%llu\n", path,
                  (unsigned long long)inode);
    return 0;
}

int btrfs_mkdir(const char* path, uint32_t mode) {
    if ((mode & 0xF000) == 0) mode |= VFS_TYPE_DIR;
    mode = VFS_TYPE_DIR | (mode & 0777);
    return btrfs_create(path, mode);
}

int btrfs_unlink(const char* path) {
    if (!btrfs_fs.mounted || !btrfs_fs.writable || !path) return -1;

    char parent[256];
    char name[256];
    if (split_parent(path, parent, sizeof(parent), name, sizeof(name)) != 0) {
        return -1;
    }

    uint64_t parent_ino = 0;
    uint64_t inode = 0;
    if (btrfs_resolve_path(parent, &parent_ino) != 0 ||
        btrfs_dir_lookup(parent_ino, name, &inode, &mut_leaf) != 0) {
        return -1;
    }

    btrfs_inode_item_t ino;
    if (btrfs_read_inode(inode, &ino) != 0) return -1;
    if ((ino.mode & 0xF000) == VFS_TYPE_DIR) {
        serial_printf("[btrfs] unlink: %s is a directory\n", path);
        return -1;
    }

    if (btrfs_journal_begin() != 0) return -1;
    if (btrfs_alloc_snapshot() != 0) {
        btrfs_journal_abort();
        return -1;
    }

    uint64_t generation = btrfs_fs.generation + 1;

    btrfs_key_t index_key;
    int have_index = (find_dir_index_key(parent_ino, name, &index_key) == 0);

    uint8_t parent_buf[256];
    uint32_t parent_size = sizeof(parent_buf);
    if (find_inode_payload(parent_ino, parent_buf, &parent_size) != 0) {
        btrfs_journal_abort();
        btrfs_alloc_rollback();
        return -1;
    }
    memcpy(parent_buf + 0x08, &generation, 8);  /* transid */

    btrfs_change_t changes[MUT_MAX_CHANGES];
    int nc = 0;
    changes[nc++] = (btrfs_change_t){ { parent_ino, BTRFS_DIR_ITEM,
                                        crc32c_name(name) }, 0, 0, 1 };
    if (have_index) {
        changes[nc++] = (btrfs_change_t){ index_key, 0, 0, 1 };
    }
    changes[nc++] = (btrfs_change_t){ { inode, BTRFS_INODE_ITEM, 0 }, 0, 0, 1 };
    changes[nc++] = (btrfs_change_t){ { inode, BTRFS_INODE_REF, parent_ino },
                                      0, 0, 1 };
    changes[nc++] = (btrfs_change_t){ { parent_ino, BTRFS_INODE_ITEM, 0 },
                                      parent_buf, parent_size, 0 };

    /* free_inode releases every data extent of the inode (items, blocks and
     * checksum ranges) inside the commit, so a large file does not overflow
     * the small caller-side change list. */

    if (btrfs_mutate_commit(generation, changes, nc, NULL, 0, inode, 1) !=
        0) {
        btrfs_journal_abort();
        btrfs_alloc_rollback();
        return -1;
    }
    serial_printf("[btrfs] unlink: %s inode=%llu\n", path,
                  (unsigned long long)inode);
    return 0;
}

int btrfs_rmdir(const char* path) {
    if (!btrfs_fs.mounted || !btrfs_fs.writable || !path) return -1;

    char parent[256];
    char name[256];
    if (split_parent(path, parent, sizeof(parent), name, sizeof(name)) != 0) {
        return -1;
    }

    uint64_t parent_ino = 0;
    uint64_t inode = 0;
    if (btrfs_resolve_path(parent, &parent_ino) != 0 ||
        btrfs_dir_lookup(parent_ino, name, &inode, &mut_leaf) != 0) {
        return -1;
    }

    btrfs_inode_item_t ino;
    if (btrfs_read_inode(inode, &ino) != 0) return -1;
    if ((ino.mode & 0xF000) != VFS_TYPE_DIR) {
        serial_printf("[btrfs] rmdir: %s is not a directory\n", path);
        return -1;
    }

    if (btrfs_journal_begin() != 0) return -1;
    if (btrfs_alloc_snapshot() != 0) {
        btrfs_journal_abort();
        return -1;
    }

    uint64_t generation = btrfs_fs.generation + 1;

    if (!directory_is_empty(inode)) {
        serial_printf("[btrfs] rmdir: %s is not empty\n", path);
        btrfs_journal_abort();
        btrfs_alloc_rollback();
        return -1;
    }

    btrfs_key_t index_key;
    int have_index = (find_dir_index_key(parent_ino, name, &index_key) == 0);

    uint8_t parent_buf[256];
    uint32_t parent_size = sizeof(parent_buf);
    if (find_inode_payload(parent_ino, parent_buf, &parent_size) != 0) {
        btrfs_journal_abort();
        btrfs_alloc_rollback();
        return -1;
    }
    memcpy(parent_buf + 0x08, &generation, 8);
    uint32_t nlink = 0;
    memcpy(&nlink, parent_buf + 0x28, 4);
    if (nlink > 0) nlink--;
    memcpy(parent_buf + 0x28, &nlink, 4);

    btrfs_change_t changes[MUT_MAX_CHANGES];
    int nc = 0;
    changes[nc++] = (btrfs_change_t){ { parent_ino, BTRFS_DIR_ITEM,
                                        crc32c_name(name) }, 0, 0, 1 };
    if (have_index) {
        changes[nc++] = (btrfs_change_t){ index_key, 0, 0, 1 };
    }
    changes[nc++] = (btrfs_change_t){ { inode, BTRFS_INODE_ITEM, 0 }, 0, 0, 1 };
    changes[nc++] = (btrfs_change_t){ { inode, BTRFS_INODE_REF, parent_ino },
                                      0, 0, 1 };
    changes[nc++] = (btrfs_change_t){ { parent_ino, BTRFS_INODE_ITEM, 0 },
                                      parent_buf, parent_size, 0 };

    if (btrfs_mutate_commit(generation, changes, nc, NULL, 0, 0, 1) != 0) {
        btrfs_journal_abort();
        btrfs_alloc_rollback();
        return -1;
    }
    serial_printf("[btrfs] rmdir: %s inode=%llu\n", path,
                  (unsigned long long)inode);
    return 0;
}

int btrfs_rename(const char* old_path, const char* new_path) {
    if (!btrfs_fs.mounted || !btrfs_fs.writable || !old_path || !new_path) {
        return -1;
    }

    char old_parent[256];
    char old_name[256];
    char new_parent[256];
    char new_name[256];
    if (split_parent(old_path, old_parent, sizeof(old_parent), old_name,
                     sizeof(old_name)) != 0 ||
        split_parent(new_path, new_parent, sizeof(new_parent), new_name,
                     sizeof(new_name)) != 0) {
        return -1;
    }

    uint64_t old_parent_ino = 0;
    uint64_t new_parent_ino = 0;
    uint64_t inode = 0;
    if (btrfs_resolve_path(old_parent, &old_parent_ino) != 0 ||
        btrfs_resolve_path(new_parent, &new_parent_ino) != 0 ||
        btrfs_dir_lookup(old_parent_ino, old_name, &inode, &mut_leaf) != 0) {
        return -1;
    }

    uint64_t existing = 0;
    if (btrfs_dir_lookup(new_parent_ino, new_name, &existing, &mut_leaf) == 0) {
        serial_printf("[btrfs] rename: %s already exists\n", new_path);
        return -1;
    }

    btrfs_inode_item_t ino;
    if (btrfs_read_inode(inode, &ino) != 0) return -1;
    int is_dir = ((ino.mode & 0xF000) == VFS_TYPE_DIR);

    if (btrfs_journal_begin() != 0) return -1;
    if (btrfs_alloc_snapshot() != 0) {
        btrfs_journal_abort();
        return -1;
    }

    uint64_t generation = btrfs_fs.generation + 1;
    uint64_t index = btrfs_alloc_next_dir_index();

    btrfs_key_t old_index_key;
    int have_old_index =
        (find_dir_index_key(old_parent_ino, old_name, &old_index_key) == 0);

    uint8_t dir_buf[512];
    uint8_t ref_buf[512];
    uint32_t dir_size = 0;
    uint32_t ref_size = 0;
    if (make_dir_item(dir_buf, sizeof(dir_buf), inode, new_name,
                      is_dir ? BTRFS_FT_DIR : BTRFS_FT_REG_FILE, generation,
                      &dir_size) != 0 ||
        make_inode_ref(ref_buf, sizeof(ref_buf), index, new_name,
                       &ref_size) != 0) {
        btrfs_journal_abort();
        btrfs_alloc_rollback();
        return -1;
    }

    uint8_t old_parent_buf[256];
    uint32_t old_parent_size = sizeof(old_parent_buf);
    if (find_inode_payload(old_parent_ino, old_parent_buf,
                           &old_parent_size) != 0) {
        btrfs_journal_abort();
        btrfs_alloc_rollback();
        return -1;
    }
    memcpy(old_parent_buf + 0x08, &generation, 8);
    if (is_dir && old_parent_ino != new_parent_ino) {
        uint32_t nlink = 0;
        memcpy(&nlink, old_parent_buf + 0x28, 4);
        if (nlink > 0) nlink--;
        memcpy(old_parent_buf + 0x28, &nlink, 4);
    }

    btrfs_change_t changes[MUT_MAX_CHANGES];
    int nc = 0;
    changes[nc++] = (btrfs_change_t){ { old_parent_ino, BTRFS_DIR_ITEM,
                                        crc32c_name(old_name) }, 0, 0, 1 };
    if (have_old_index) {
        changes[nc++] = (btrfs_change_t){ old_index_key, 0, 0, 1 };
    }
    changes[nc++] = (btrfs_change_t){ { new_parent_ino, BTRFS_DIR_ITEM,
                                        crc32c_name(new_name) },
                                      dir_buf, dir_size, 0 };
    changes[nc++] = (btrfs_change_t){ { new_parent_ino, BTRFS_DIR_INDEX, index },
                                      dir_buf, dir_size, 0 };

    if (old_parent_ino == new_parent_ino) {
        /* Same key: replace the payload with the new name/index. */
        changes[nc++] = (btrfs_change_t){ { inode, BTRFS_INODE_REF,
                                            old_parent_ino },
                                          ref_buf, ref_size, 0 };
    } else {
        changes[nc++] = (btrfs_change_t){ { inode, BTRFS_INODE_REF,
                                            old_parent_ino }, 0, 0, 1 };
        changes[nc++] = (btrfs_change_t){ { inode, BTRFS_INODE_REF,
                                            new_parent_ino },
                                          ref_buf, ref_size, 0 };
    }

    uint8_t inode_buf[256];
    uint32_t inode_size = sizeof(inode_buf);
    if (find_inode_payload(inode, inode_buf, &inode_size) != 0) {
        btrfs_journal_abort();
        btrfs_alloc_rollback();
        return -1;
    }
    memcpy(inode_buf + 0x08, &generation, 8);
    changes[nc++] = (btrfs_change_t){ { inode, BTRFS_INODE_ITEM, 0 },
                                      inode_buf, inode_size, 0 };

    changes[nc++] = (btrfs_change_t){ { old_parent_ino, BTRFS_INODE_ITEM, 0 },
                                      old_parent_buf, old_parent_size, 0 };

    if (new_parent_ino != old_parent_ino) {
        uint8_t new_parent_buf[256];
        uint32_t new_parent_size = sizeof(new_parent_buf);
        if (find_inode_payload(new_parent_ino, new_parent_buf,
                               &new_parent_size) != 0) {
            btrfs_journal_abort();
            btrfs_alloc_rollback();
            return -1;
        }
        memcpy(new_parent_buf + 0x08, &generation, 8);
        memcpy(new_parent_buf + 0x48, &index, 8);
        if (is_dir) {
            uint32_t nlink = 0;
            memcpy(&nlink, new_parent_buf + 0x28, 4);
            nlink++;
            memcpy(new_parent_buf + 0x28, &nlink, 4);
        }
        changes[nc++] = (btrfs_change_t){ { new_parent_ino, BTRFS_INODE_ITEM,
                                            0 },
                                          new_parent_buf, new_parent_size, 0 };
    } else {
        memcpy(old_parent_buf + 0x48, &index, 8);
        /* The parent inode change was already added above; re-add it so the
         * updated sequence wins over the first copy. */
        changes[nc++] = (btrfs_change_t){ { old_parent_ino, BTRFS_INODE_ITEM,
                                            0 },
                                          old_parent_buf, old_parent_size, 0 };
    }

    if (btrfs_mutate_commit(generation, changes, nc, NULL, 0, 0, 1) != 0) {
        btrfs_journal_abort();
        btrfs_alloc_rollback();
        return -1;
    }
    serial_printf("[btrfs] rename: %s -> %s inode=%llu\n", old_path,
                  new_path, (unsigned long long)inode);
    return 0;
}
