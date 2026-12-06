/* S3 Btrfs data-path self-test.
 *
 * Runs only in the BTRFS_DATA_TEST profile against the writable fixture
 * (label NOVATBTRFSDATA). Boot 1 creates a file, writes pattern A, fsyncs and
 * verifies it, then stages pattern B and stops exactly at the journal commit
 * point without applying it. The host kills QEMU and checks that the on-disk
 * tree still describes A. Boot 2 replays the committed B transaction, appends
 * pattern C, truncates the file, fsyncs and verifies the result. Boot 3 is a
 * cold boot that must see the same data and checksums.
 */

#include <stdint.h>
#include <stddef.h>
#include <drivers/block.h>
#include <drivers/serial.h>
#include <fs/btrfs.h>
#include <fs/btrfs_tree.h>
#include <fs/btrfs_selftest.h>
#include <lib/string.h>

#if defined(BTRFS_DATA_TEST) && BTRFS_DATA_TEST

#define DATA_FIXTURE_LABEL "NOVATBTRFSDATA"
#define DATA_FILE "/disk/s3data.bin"
#define DATA_MARKER "/disk/s3done"
#define DATA_BUF_SIZE 16384u
#define DATA_A_LEN 8192u
#define DATA_B_LEN 8192u
#define DATA_C_LEN 4096u
#define DATA_FINAL_LEN 10240u

extern void btrfs_data_test_set_commit_apply(int apply);

static int data_failures;
static char data_device[BLOCK_NAME_MAX];
static uint8_t data_read_buf[DATA_BUF_SIZE];
static uint8_t data_expect_buf[DATA_BUF_SIZE];

static void data_result(const char* name, int ok) {
    serial_printf("[btrfs-data-test] %s %s\n", name, ok ? "PASS" : "FAIL");
    if (!ok) data_failures++;
}

static void fill_pattern(uint8_t* out, uint32_t length, uint32_t mul,
                         uint32_t add) {
    for (uint32_t i = 0; i < length; i++) {
        out[i] = (uint8_t)((i * mul + add) & 0xFFu);
    }
}

static const char* find_data_fixture(void) {
    static uint8_t raw[BTRFS_SUPER_INFO_SIZE];

    int devices = block_get_count();
    for (int i = 0; i < devices; i++) {
        const char* device = block_get_name(i);
        if (!device) continue;
        int ok = 1;
        for (uint32_t sector = 0; sector < BTRFS_SUPER_INFO_SIZE / 512;
             sector++) {
            if (block_read(device,
                           (uint32_t)(BTRFS_SUPER_INFO_OFFSET / 512) + sector,
                           1, raw + sector * 512) != 1) {
                ok = 0;
                break;
            }
        }
        if (!ok) continue;
        if (memcmp(raw + 0x40, BTRFS_MAGIC, BTRFS_MAGIC_LEN) != 0) continue;

        const char* label = (const char*)raw + BTRFS_SUPER_LABEL_OFFSET;
        if (strncmp(label, DATA_FIXTURE_LABEL,
                    strlen(DATA_FIXTURE_LABEL)) != 0) {
            continue;
        }
        strncpy(data_device, device, sizeof(data_device) - 1);
        data_device[sizeof(data_device) - 1] = '\0';
        return data_device;
    }
    return NULL;
}

static int path_exists(const char* path) {
    uint64_t inode = 0;
    return btrfs_resolve_path(path, &inode) == 0;
}

static int read_whole_file(const char* path, uint8_t* out, uint32_t capacity,
                           uint32_t* out_len) {
    btrfs_inode_item_t st;
    if (btrfs_stat(path, &st) != 0 || st.size > capacity) return -1;
    int fd = btrfs_open(path);
    if (fd < 0) return -1;
    int n = btrfs_read(fd, out, (uint32_t)st.size);
    btrfs_close_file(fd);
    if (n != (int)st.size) return -1;
    if (out_len) *out_len = (uint32_t)n;
    return 0;
}

static int create_and_write(const char* path, const uint8_t* buf,
                            uint32_t len) {
    if (btrfs_create(path, 0644) != 0) return -1;
    int fd = btrfs_open(path);
    if (fd < 0) return -1;
    int n = btrfs_write(fd, buf, len);
    btrfs_close_file(fd);
    return n == (int)len ? 0 : -1;
}

static int rewrite_file(const char* path, const uint8_t* buf, uint32_t len) {
    int fd = btrfs_open(path);
    if (fd < 0) return -1;
    if (btrfs_seek(fd, 0) != 0) {
        btrfs_close_file(fd);
        return -1;
    }
    int n = btrfs_write(fd, buf, len);
    btrfs_close_file(fd);
    return n == (int)len ? 0 : -1;
}

static int append_file(const char* path, const uint8_t* buf, uint32_t len) {
    btrfs_inode_item_t st;
    if (btrfs_stat(path, &st) != 0) return -1;
    int fd = btrfs_open(path);
    if (fd < 0) return -1;
    if (btrfs_seek(fd, st.size) != 0) {
        btrfs_close_file(fd);
        return -1;
    }
    int n = btrfs_write(fd, buf, len);
    btrfs_close_file(fd);
    return n == (int)len ? 0 : -1;
}

static int remount(void) {
    btrfs_fs.mounted = 0;
    btrfs_fs.writable = 0;
    btrfs_tree_cache_reset();
    return btrfs_mount_rw(data_device);
}

static int verify_originals(void) {
    static const char hello[] = "NovaT btrfs fixture v1\n";
    static const char readme[] = "nested readme from the btrfs fixture\n";
    uint32_t len = 0;

    if (read_whole_file("/disk/hello.txt", data_read_buf, DATA_BUF_SIZE,
                        &len) != 0 ||
        len != sizeof(hello) - 1 ||
        memcmp(data_read_buf, hello, sizeof(hello) - 1) != 0) {
        return 0;
    }
    if (read_whole_file("/disk/docs/readme.txt", data_read_buf, DATA_BUF_SIZE,
                        &len) != 0 ||
        len != sizeof(readme) - 1 ||
        memcmp(data_read_buf, readme, sizeof(readme) - 1) != 0) {
        return 0;
    }
    if (read_whole_file("/disk/big.bin", data_read_buf, DATA_BUF_SIZE,
                        &len) != 0 || len != 12288) {
        return 0;
    }
    for (uint32_t i = 0; i < 12288; i++) {
        if (data_read_buf[i] != (uint8_t)((i * 7u + 3u) & 0xFFu)) return 0;
    }
    if (read_whole_file("/disk/sparse.bin", data_read_buf, DATA_BUF_SIZE,
                        &len) != 0 || len != 8192) {
        return 0;
    }
    for (uint32_t i = 0; i < 4096; i++) {
        if (data_read_buf[i] != (uint8_t)((i * 11u + 5u) & 0xFFu)) return 0;
    }
    for (uint32_t i = 4096; i < 8192; i++) {
        if (data_read_buf[i] != 0) return 0;
    }
    return 1;
}

static void phase_create_and_crash(void) {
    uint32_t len = 0;

    fill_pattern(data_expect_buf, DATA_A_LEN, 11, 3);
    if (create_and_write(DATA_FILE, data_expect_buf, DATA_A_LEN) != 0) {
        data_result("write pattern A", 0);
        return;
    }
    data_result("write pattern A", 1);
    data_result("fsync A", btrfs_sync() == 0);

    if (read_whole_file(DATA_FILE, data_read_buf, DATA_BUF_SIZE, &len) == 0 &&
        len == DATA_A_LEN &&
        memcmp(data_read_buf, data_expect_buf, DATA_A_LEN) == 0) {
        data_result("read back A", 1);
    } else {
        data_result("read back A", 0);
    }

    /* Stage pattern B and stop at the journal commit point. The on-disk tree
     * must still describe A until the next mount replays the journal. */
    fill_pattern(data_expect_buf, DATA_B_LEN, 13, 7);
    btrfs_data_test_set_commit_apply(0);
    int staged = rewrite_file(DATA_FILE, data_expect_buf, DATA_B_LEN);
    btrfs_data_test_set_commit_apply(1);
    if (staged != 0) {
        data_result("stage B at commit point", 0);
        return;
    }
    data_result("stage B at commit point", 1);

    fill_pattern(data_expect_buf, DATA_A_LEN, 11, 3);
    if (read_whole_file(DATA_FILE, data_read_buf, DATA_BUF_SIZE, &len) == 0 &&
        len == DATA_A_LEN &&
        memcmp(data_read_buf, data_expect_buf, DATA_A_LEN) == 0) {
        data_result("old data survives before apply", 1);
    } else {
        data_result("old data survives before apply", 0);
    }

    serial_puts("[btrfs-data-test] CRASH_AFTER_COMMIT\n");
    for (;;) {
        __asm__ __volatile__("hlt");
    }
}

static void phase_replay_append_truncate(void) {
    uint32_t len = 0;

    fill_pattern(data_expect_buf, DATA_B_LEN, 13, 7);
    if (read_whole_file(DATA_FILE, data_read_buf, DATA_BUF_SIZE, &len) == 0 &&
        len == DATA_B_LEN &&
        memcmp(data_read_buf, data_expect_buf, DATA_B_LEN) == 0) {
        data_result("replay after crash", 1);
    } else {
        data_result("replay after crash", 0);
    }

    fill_pattern(data_expect_buf + DATA_B_LEN, DATA_C_LEN, 17, 9);
    if (append_file(DATA_FILE, data_expect_buf + DATA_B_LEN, DATA_C_LEN) != 0) {
        data_result("append", 0);
        return;
    }
    data_result("append", 1);
    data_result("fsync append", btrfs_sync() == 0);

    if (read_whole_file(DATA_FILE, data_read_buf, DATA_BUF_SIZE, &len) == 0 &&
        len == DATA_B_LEN + DATA_C_LEN &&
        memcmp(data_read_buf, data_expect_buf,
               DATA_B_LEN + DATA_C_LEN) == 0) {
        data_result("append read back", 1);
    } else {
        data_result("append read back", 0);
    }

    if (btrfs_truncate(DATA_FILE, DATA_FINAL_LEN) != 0) {
        data_result("truncate", 0);
        return;
    }
    data_result("truncate", 1);
    data_result("fsync truncate", btrfs_sync() == 0);

    if (read_whole_file(DATA_FILE, data_read_buf, DATA_BUF_SIZE, &len) == 0 &&
        len == DATA_FINAL_LEN &&
        memcmp(data_read_buf, data_expect_buf, DATA_FINAL_LEN) == 0) {
        data_result("truncate read back", 1);
    } else {
        data_result("truncate read back", 0);
    }

    if (remount() != 0) {
        data_result("remount", 0);
        return;
    }
    data_result("remount", 1);
    if (read_whole_file(DATA_FILE, data_read_buf, DATA_BUF_SIZE, &len) == 0 &&
        len == DATA_FINAL_LEN &&
        memcmp(data_read_buf, data_expect_buf, DATA_FINAL_LEN) == 0) {
        data_result("state after remount", 1);
    } else {
        data_result("state after remount", 0);
    }

    if (btrfs_create(DATA_MARKER, 0644) != 0) {
        data_result("create marker", 0);
    } else {
        data_result("create marker", 1);
    }
    data_result("originals intact", verify_originals());
}

static void phase_verify_final(void) {
    uint32_t len = 0;

    fill_pattern(data_expect_buf, DATA_B_LEN, 13, 7);
    fill_pattern(data_expect_buf + DATA_B_LEN, DATA_C_LEN, 17, 9);

    if (read_whole_file(DATA_FILE, data_read_buf, DATA_BUF_SIZE, &len) == 0 &&
        len == DATA_FINAL_LEN &&
        memcmp(data_read_buf, data_expect_buf, DATA_FINAL_LEN) == 0) {
        data_result("final content after cold boot", 1);
    } else {
        data_result("final content after cold boot", 0);
    }
    data_result("marker present", path_exists(DATA_MARKER));
    data_result("originals intact", verify_originals());
}

void btrfs_data_selftest_run(void) {
    serial_puts("[btrfs-data-test] start\n");
    data_failures = 0;

    const char* device = find_data_fixture();
    if (!device) {
        serial_puts("[btrfs-data-test] writable fixture not found FAIL\n");
        serial_puts("[btrfs-data-test] FAIL\n");
        return;
    }
    serial_printf("[btrfs-data-test] fixture device=%s\n", device);

    btrfs_set_mount_path("/disk");
    if (btrfs_mount_rw(device) != 0) {
        data_result("mount read-write", 0);
        serial_puts("[btrfs-data-test] FAIL\n");
        return;
    }
    data_result("mount read-write", 1);

    int have_file = path_exists(DATA_FILE);
    int have_marker = path_exists(DATA_MARKER);

    if (have_marker) {
        phase_verify_final();
    } else if (have_file) {
        phase_replay_append_truncate();
    } else {
        phase_create_and_crash();
    }

    btrfs_fs.mounted = 0;
    btrfs_fs.writable = 0;
    btrfs_tree_cache_reset();

    if (data_failures == 0) {
        serial_puts("[btrfs-data-test] PASS\n");
    } else {
        serial_printf("[btrfs-data-test] FAIL (%d failure(s))\n",
                      data_failures);
    }
}

#endif /* BTRFS_DATA_TEST */
