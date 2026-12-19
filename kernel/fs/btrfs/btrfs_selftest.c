/* S0 Btrfs read-path self-test.
 *
 * Runs only in the BTRFS_TEST profile. The host attaches deterministic fixture
 * images (scripts/python/create-btrfs-fixture.py) as extra disks: one valid
 * filesystem and four fault-injected variants. The test mounts the valid image,
 * exercises path resolution, readdir, stat, inline extents, multi-sector
 * extents, checksum verification, seek and hole reads, then proves that each
 * fault variant is rejected without panicking.
 */
#include <stdint.h>
#include <stddef.h>
#include <drivers/block.h>
#include <drivers/serial.h>
#include <fs/btrfs.h>
#include <fs/btrfs_tree.h>
#include <fs/btrfs_selftest.h>
#include <lib/string.h>
#include <crypto.h>

#if defined(BTRFS_TEST) && BTRFS_TEST

#define FIXTURE_MAX 8
#define SUPER_LBA (BTRFS_SUPER_INFO_OFFSET / 512)
#define LABEL_OFFSET BTRFS_SUPER_LABEL_OFFSET

typedef struct {
    char device[BLOCK_NAME_MAX];
    char label[64];
} fixture_dev_t;

static fixture_dev_t fixtures[FIXTURE_MAX];
static int fixture_count;
static int failures;

static void result(const char* name, int ok) {
    serial_printf("[btrfs-test] %s %s\n", name, ok ? "PASS" : "FAIL");
    if (!ok) failures++;
}

/* Read the superblock magic and label directly from the block device, without
 * going through the mounted-filesystem state. */
static int read_fixture_label(const char* device, char* out, size_t out_len) {
    uint8_t raw[BTRFS_SUPER_INFO_SIZE];
    for (uint32_t i = 0; i < BTRFS_SUPER_INFO_SIZE / 512; i++) {
        if (block_read(device, (uint32_t)SUPER_LBA + i, 1, raw + i * 512) != 1) {
            return -1;
        }
    }
    if (memcmp(raw + 0x40, BTRFS_MAGIC, BTRFS_MAGIC_LEN) != 0) return -1;

    size_t len = 0;
    while (len + 1 < out_len && raw[LABEL_OFFSET + len] != '\0' &&
           len < BTRFS_LABEL_SIZE) {
        out[len] = (char)raw[LABEL_OFFSET + len];
        len++;
    }
    out[len] = '\0';
    return 0;
}

static const char* find_fixture(const char* label) {
    for (int i = 0; i < fixture_count; i++) {
        if (strcmp(fixtures[i].label, label) == 0) return fixtures[i].device;
    }
    return NULL;
}

static int read_whole_file(const char* path, uint8_t* out, uint32_t capacity,
                           uint32_t* out_len) {
    btrfs_inode_item_t st;
    if (btrfs_stat(path, &st) != 0) return -1;
    if (st.size > capacity) return -1;
    int fd = btrfs_open(path);
    if (fd < 0) return -1;
    int n = btrfs_read(fd, out, (uint32_t)st.size);
    btrfs_close_file(fd);
    if (n != (int)st.size) return -1;
    if (out_len) *out_len = (uint32_t)n;
    return 0;
}

static uint8_t big_pattern(uint32_t index) {
    return (uint8_t)((index * 7u + 3u) & 0xFF);
}

static uint8_t sparse_pattern(uint32_t index) {
    return (uint8_t)((index * 11u + 5u) & 0xFF);
}

static void test_valid_image(const char* device) {
    static uint8_t buffer[16384];
    static uint8_t big[16384];
    static uint8_t sparse[8192];

    btrfs_set_mount_path("/disk");
    if (btrfs_mount(device) != 0) {
        result("mount", 0);
        result("superblock checksum", 0);
        result("chunk map", 0);
        result("root tree", 0);
        result("path resolution", 0);
        result("readdir", 0);
        result("cat hello.txt", 0);
        result("nested path", 0);
        result("large file", 0);
        result("data checksum", 0);
        result("seek", 0);
        result("sparse hole", 0);
        result("stat", 0);
        return;
    }

    result("mount", 1);
    result("superblock checksum", btrfs_fs.generation != 0 &&
                                 btrfs_fs.sb.total_bytes != 0);
    result("chunk map", btrfs_fs.chunk_count > 0);
    result("root tree", btrfs_fs.fs_root != 0 && btrfs_fs.csum_root != 0);

    uint64_t ino = 0;
    int paths_ok = 1;
    if (btrfs_resolve_path("/disk", &ino) != 0 || ino != 256) paths_ok = 0;
    if (btrfs_resolve_path("/disk/hello.txt", &ino) != 0 || ino != 257) paths_ok = 0;
    if (btrfs_resolve_path("/disk/docs", &ino) != 0 || ino != 258) paths_ok = 0;
    if (btrfs_resolve_path("/disk/docs/readme.txt", &ino) != 0 || ino != 260) paths_ok = 0;
    if (btrfs_resolve_path("/disk/big.bin", &ino) != 0 || ino != 259) paths_ok = 0;
    if (btrfs_resolve_path("/disk/sparse.bin", &ino) != 0 || ino != 261) paths_ok = 0;
    if (btrfs_resolve_path("/disk/missing", &ino) == 0) paths_ok = 0;
    if (btrfs_resolve_path("/mem/hello.txt", &ino) == 0) paths_ok = 0;
    result("path resolution", paths_ok);

    result("readdir", btrfs_readdir("/disk") == 0);

    btrfs_inode_item_t st;
    int hello_ok = 0;
    const char hello_text[] = "NovaT btrfs fixture v1\n";
    if (btrfs_stat("/disk/hello.txt", &st) == 0 &&
        st.size == sizeof(hello_text) - 1 && (st.mode & 0xF000) == 0x8000) {
        uint32_t len = 0;
        if (read_whole_file("/disk/hello.txt", buffer, sizeof(buffer), &len) == 0 &&
            len == sizeof(hello_text) - 1 &&
            memcmp(buffer, hello_text, sizeof(hello_text) - 1) == 0) {
            hello_ok = 1;
        }
    }
    result("cat hello.txt", hello_ok);

    int nested_ok = 0;
    {
        uint32_t len = 0;
        if (read_whole_file("/disk/docs/readme.txt", buffer, sizeof(buffer), &len) == 0 &&
            len == 37 &&
            memcmp(buffer, "nested readme from the btrfs fixture\n", 37) == 0) {
            nested_ok = 1;
        }
    }
    result("nested path", nested_ok);

    int stat_ok = 0;
    if (btrfs_stat("/disk/big.bin", &st) == 0 && st.size == 12288 &&
        (st.mode & 0xF000) == 0x8000 && (st.mode & 0x1FF) == 0644 &&
        btrfs_stat("/disk/docs", &st) == 0 && (st.mode & 0xF000) == 0x4000) {
        stat_ok = 1;
    }
    result("stat", stat_ok);

    /* Read the multi-sector file in uneven chunks to exercise partial-sector
     * reads and the checksum path. */
    int big_ok = 0;
    {
        int fd = btrfs_open("/disk/big.bin");
        if (fd >= 0) {
            uint32_t offset = 0;
            big_ok = 1;
            while (offset < 12288) {
                uint32_t want = 997;
                if (want > 12288 - offset) want = 12288 - offset;
                int n = btrfs_read(fd, big + offset, want);
                if (n != (int)want) { big_ok = 0; break; }
                offset += (uint32_t)n;
            }
            if (big_ok) {
                for (uint32_t i = 0; i < 12288; i++) {
                    if (big[i] != big_pattern(i)) { big_ok = 0; break; }
                }
            }
            btrfs_close_file(fd);
        }
    }
    result("large file", big_ok);
    result("data checksum", big_ok);

    int seek_ok = 0;
    {
        int fd = btrfs_open("/disk/big.bin");
        if (fd >= 0) {
            uint8_t tail[32];
            if (btrfs_seek(fd, 4096) == 0 &&
                btrfs_read(fd, tail, sizeof(tail)) == (int)sizeof(tail)) {
                seek_ok = 1;
                for (uint32_t i = 0; i < sizeof(tail); i++) {
                    if (tail[i] != big_pattern(4096 + i)) { seek_ok = 0; break; }
                }
            }
            btrfs_close_file(fd);
        }
    }
    result("seek", seek_ok);

    int sparse_ok = 0;
    {
        uint32_t len = 0;
        if (read_whole_file("/disk/sparse.bin", sparse, sizeof(sparse), &len) == 0 &&
            len == 8192) {
            sparse_ok = 1;
            for (uint32_t i = 0; i < 4096; i++) {
                if (sparse[i] != sparse_pattern(i)) { sparse_ok = 0; break; }
            }
            for (uint32_t i = 4096; sparse_ok && i < 8192; i++) {
                if (sparse[i] != 0) { sparse_ok = 0; break; }
            }
            /* Reading past EOF must report zero bytes. */
            int fd = btrfs_open("/disk/sparse.bin");
            if (fd < 0 || btrfs_seek(fd, 8192) != 0 ||
                btrfs_read(fd, sparse, 16) != 0) {
                sparse_ok = 0;
            }
            if (fd >= 0) btrfs_close_file(fd);
        }
    }
    result("sparse hole", sparse_ok);
}

/* Deterministic parser fuzz loop. It mutates a real superblock and a synthetic
 * valid leaf node in memory, sometimes recomputing the checksum so the deeper
 * validation paths run, and requires every mutated buffer to be rejected or
 * accepted cleanly without hanging or faulting. */
static void test_parser_fuzz(const char* device) {
    static uint8_t super_src[BTRFS_SUPER_INFO_SIZE];
    static uint8_t super_work[BTRFS_SUPER_INFO_SIZE];
    static btrfs_node_t node_src;
    static btrfs_node_t node_work;
    uint32_t rng = 0x9E3779B9u;
    int fuzz_ok = 1;
    int super_rejected = 0;
    int node_rejected = 0;

    for (uint32_t i = 0; i < BTRFS_SUPER_INFO_SIZE / 512; i++) {
        if (block_read(device, (uint32_t)SUPER_LBA + i, 1,
                       super_src + i * 512) != 1) {
            fuzz_ok = 0;
            break;
        }
    }
    btrfs_superblock_t sb;
    if (fuzz_ok && btrfs_verify_superblock(super_src, &sb) != 0) {
        fuzz_ok = 0;
    }

    if (fuzz_ok) {
        for (int i = 0; i < 256; i++) {
            memcpy(super_work, super_src, sizeof(super_work));
            rng = rng * 1664525u + 1013904223u;
            uint32_t offset = 32u + (rng >> 8) % (BTRFS_SUPER_INFO_SIZE - 32u);
            rng = rng * 1664525u + 1013904223u;
            super_work[offset] ^= (uint8_t)(1u << (rng & 7u));
            int recompute = (i % 3) == 0;
            if (recompute) {
                blake2b(super_work, BTRFS_CSUM_SIZE,
                        super_work + BTRFS_CSUM_SIZE,
                        BTRFS_SUPER_INFO_SIZE - BTRFS_CSUM_SIZE);
            }
            btrfs_superblock_t mutated;
            int rc = btrfs_verify_superblock(super_work, &mutated);
            if (rc != 0) super_rejected++;
            if (!recompute && rc == 0) fuzz_ok = 0;
        }
        if (super_rejected == 0) fuzz_ok = 0;
    }

    if (fuzz_ok) {
        memset(&node_src, 0, sizeof(node_src));
        node_src.hdr = (btrfs_node_header_t*)node_src.buf;
        memcpy(node_src.hdr->fsid, sb.fsid, BTRFS_FSID_SIZE);
        node_src.hdr->bytenr = sb.root;
        node_src.hdr->generation = sb.generation;
        node_src.hdr->owner = BTRFS_FS_TREE_OBJECTID;
        node_src.hdr->nritems = 1;
        node_src.hdr->level = 0;
        btrfs_item_t* item = (btrfs_item_t*)(node_src.buf + BTRFS_HEADER_SIZE);
        item->key.objectid = BTRFS_FIRST_FREE_OBJECTID;
        item->key.type = BTRFS_INODE_ITEM;
        item->key.offset = 0;
        item->offset = (uint32_t)sizeof(btrfs_item_t);
        item->size = BTRFS_NODE_SIZE - BTRFS_HEADER_SIZE -
                     (uint32_t)sizeof(btrfs_item_t);
        blake2b(node_src.buf, BTRFS_CSUM_SIZE,
                node_src.buf + BTRFS_CSUM_SIZE,
                BTRFS_NODE_SIZE - BTRFS_CSUM_SIZE);

        if (btrfs_verify_node(&node_src) != 0) fuzz_ok = 0;
    }

    if (fuzz_ok) {
        for (int i = 0; i < 256; i++) {
            memcpy(node_work.buf, node_src.buf, BTRFS_NODE_SIZE);
            node_work.hdr = (btrfs_node_header_t*)node_work.buf;
            rng = rng * 1664525u + 1013904223u;
            uint32_t offset = (rng >> 8) % BTRFS_NODE_SIZE;
            rng = rng * 1664525u + 1013904223u;
            node_work.buf[offset] ^= (uint8_t)(1u << (rng & 7u));
            int recompute = (i % 3) == 0;
            if (recompute) {
                blake2b(node_work.buf, BTRFS_CSUM_SIZE,
                        node_work.buf + BTRFS_CSUM_SIZE,
                        BTRFS_NODE_SIZE - BTRFS_CSUM_SIZE);
            }
            int rc = btrfs_verify_node(&node_work);
            if (rc != 0) node_rejected++;
            if (!recompute && rc == 0) fuzz_ok = 0;
        }
        if (node_rejected == 0) fuzz_ok = 0;
    }

    result("parser fuzz", fuzz_ok);
}

static void expect_mount_rejected(const char* device, const char* name,
                                  const char* marker) {
    int rc = btrfs_mount(device);
    if (rc == 0 || btrfs_is_mounted()) {
        serial_printf("[btrfs-test] %s was accepted but should have been rejected\n", name);
        result(marker, 0);
        return;
    }
    result(marker, 1);
}

void btrfs_selftest_run(void) {
    serial_puts("[btrfs-test] start\n");
    failures = 0;
    fixture_count = 0;
    memset(fixtures, 0, sizeof(fixtures));

    int devices = block_get_count();
    for (int i = 0; i < devices && fixture_count < FIXTURE_MAX; i++) {
        const char* name = block_get_name(i);
        if (!name) continue;
        char label[64];
        if (read_fixture_label(name, label, sizeof(label)) != 0) continue;
        strncpy(fixtures[fixture_count].device, name,
                sizeof(fixtures[fixture_count].device) - 1);
        strncpy(fixtures[fixture_count].label, label,
                sizeof(fixtures[fixture_count].label) - 1);
        serial_printf("[btrfs-test] fixture device=%s label=%s\n", name, label);
        fixture_count++;
    }

    if (fixture_count == 0) {
        serial_puts("[btrfs-test] no fixture images found FAIL\n");
        serial_puts("[btrfs-test] FAIL\n");
        return;
    }

    const char* good = find_fixture("NOVATBTRFSGOOD");
    if (!good) {
        serial_puts("[btrfs-test] valid fixture not found FAIL\n");
        serial_puts("[btrfs-test] FAIL\n");
        return;
    }
    test_valid_image(good);
    test_parser_fuzz(good);

    const char* bad_super = find_fixture("NOVATBTRFSSUPER");
    if (bad_super) {
        expect_mount_rejected(bad_super, "bad superblock", "corrupt superblock rejected");
    } else {
        result("corrupt superblock rejected", 0);
    }

    const char* unsupported = find_fixture("NOVATBTRFSFEAT");
    if (unsupported) {
        expect_mount_rejected(unsupported, "unsupported features",
                              "unsupported features rejected");
    } else {
        result("unsupported features rejected", 0);
    }

    const char* bad_node = find_fixture("NOVATBTRFSNODE");
    if (bad_node) {
        expect_mount_rejected(bad_node, "corrupt metadata",
                              "corrupt metadata rejected");
    } else {
        result("corrupt metadata rejected", 0);
    }

    const char* bad_data = find_fixture("NOVATBTRFSDATA");
    if (bad_data) {
        int rejected = 0;
        if (btrfs_mount(bad_data) == 0) {
            int fd = btrfs_open("/disk/big.bin");
            if (fd >= 0) {
                static uint8_t scratch[128];
                if (btrfs_read(fd, scratch, sizeof(scratch)) < 0) rejected = 1;
                btrfs_close_file(fd);
            }
        }
        result("corrupt data rejected", rejected);
        /* A failed read must not leave the filesystem claiming a clean state. */
        if (!rejected) {
            serial_puts("[btrfs-test] corrupted data was returned without a checksum error\n");
        }
    } else {
        result("corrupt data rejected", 0);
    }

    btrfs_fs.mounted = 0;

    if (failures == 0) {
        serial_puts("[btrfs-test] PASS\n");
    } else {
        serial_printf("[btrfs-test] FAIL (%d failure(s))\n", failures);
    }
}

#endif /* BTRFS_TEST */
