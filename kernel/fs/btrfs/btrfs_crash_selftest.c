/* S4 durability self-test.
 *
 * Runs only in the STORAGE_CRASH_TEST profile against a disposable writable
 * fixture. The host selects one scenario and phase per boot through a control
 * block in the fixture's reserved pre-journal area (offset 0x1F000), so a single
 * kernel image can model the whole power-loss matrix:
 *
 *   1. create W, reboot, read W, update to X, reboot, read X
 *   2. interrupt a rewrite before the journal COMMITTED header (W survives)
 *   3. interrupt after the COMMITTED header (replay makes X durable)
 *   4. tear the newest journal header (fall back to the previous commit, W)
 *   5. corrupt the superblock (mount must fail with a diagnostic)
 *   6. corrupt a file data block (read must report a checksum mismatch)
 *   7. corrupt a tree block (mount must fail with a diagnostic)
 */

#include <stdint.h>
#include <stddef.h>
#include <drivers/block.h>
#include <drivers/serial.h>
#include <fs/btrfs.h>
#include <fs/btrfs_journal.h>
#include <fs/btrfs_selftest.h>
#include <fs/btrfs_tree.h>
#include <lib/string.h>

#if defined(STORAGE_CRASH_TEST) && STORAGE_CRASH_TEST

#define S4_FILE "/disk/s4data.bin"
#define S4_BUF_SIZE 16384u
#define S4_A_LEN 8192u
#define S4_B_LEN 12288u

#define S4_SCENARIO_CYCLE           1u
#define S4_SCENARIO_CRASH_BEFORE    2u
#define S4_SCENARIO_CRASH_AFTER     3u
#define S4_SCENARIO_TORN_HEADER     4u
#define S4_SCENARIO_BAD_SUPERBLOCK  5u
#define S4_SCENARIO_BAD_DATA        6u
#define S4_SCENARIO_BAD_TREE        7u

#define S4_CONTROL_MAGIC "NVTS4CTL"
#define S4_CONTROL_OFFSET 0x1F000ULL

extern void btrfs_data_crash_set_commit_mode(int mode);

typedef struct {
    uint8_t magic[8];
    uint32_t version;
    uint32_t scenario;
    uint32_t phase;
    uint32_t reserved;
} s4_control_t;

static int s4_failures;
static char s4_device[BLOCK_NAME_MAX];
static uint8_t s4_read_buf[S4_BUF_SIZE];
static uint8_t s4_expect_buf[S4_BUF_SIZE];

static void s4_result(const char* name, int ok) {
    serial_printf("[btrfs-storage-crash-test] %s %s\n", name,
                  ok ? "PASS" : "FAIL");
    if (!ok) s4_failures++;
}

static void s4_fill_pattern(uint8_t* out, uint32_t length, uint32_t mul,
                            uint32_t add) {
    for (uint32_t i = 0; i < length; i++) {
        out[i] = (uint8_t)((i * mul + add) & 0xFFu);
    }
}

static void __attribute__((noreturn)) s4_halt(void) {
    for (;;) {
        __asm__ __volatile__("cli; hlt");
    }
}

/* The control block lives in the reserved first-megabyte area between the
 * primary superblock and the journal (0x1F000), outside every chunk and outside
 * the journal range, so it can select a phase even when the superblock is
 * deliberately corrupt. */
static int s4_load_control(s4_control_t* out) {
    int devices = block_get_count();
    uint32_t lba = (uint32_t)(S4_CONTROL_OFFSET / 512ULL);

    for (int i = 0; i < devices; i++) {
        const char* device = block_get_name(i);
        if (!device) continue;

        uint8_t sector[512];
        if (block_read(device, lba, 1, sector) != 1) {
            continue;
        }
        if (memcmp(sector, S4_CONTROL_MAGIC, 8) != 0) continue;

        s4_control_t control;
        memcpy(&control, sector, sizeof(control));
        if (control.version != 1) continue;

        *out = control;
        strncpy(s4_device, device, sizeof(s4_device) - 1);
        s4_device[sizeof(s4_device) - 1] = '\0';
        return 0;
    }
    return -1;
}

static int s4_mount(void) {
    btrfs_set_mount_path("/disk");
    return btrfs_mount_rw(s4_device);
}

static void s4_unmount(void) {
    btrfs_fs.mounted = 0;
    btrfs_fs.writable = 0;
    btrfs_tree_cache_reset();
}

static uint32_t s4_read_whole(const char* path, uint8_t* out,
                              uint32_t capacity) {
    btrfs_inode_item_t st;
    if (btrfs_stat(path, &st) != 0 || st.size > capacity) return 0xFFFFFFFFu;
    int fd = btrfs_open(path);
    if (fd < 0) return 0xFFFFFFFFu;
    int n = btrfs_read(fd, out, (uint32_t)st.size);
    btrfs_close_file(fd);
    if (n < 0) return 0xFFFFFFFFu;
    return (uint32_t)n;
}

static int s4_content_matches(const uint8_t* expected, uint32_t length) {
    uint32_t got = s4_read_whole(S4_FILE, s4_read_buf, S4_BUF_SIZE);
    return got == length && memcmp(s4_read_buf, expected, length) == 0;
}

static int s4_create_and_write(const uint8_t* buf, uint32_t len) {
    if (btrfs_create(S4_FILE, 0644) != 0) return -1;
    int fd = btrfs_open(S4_FILE);
    if (fd < 0) return -1;
    int n = btrfs_write(fd, buf, len);
    btrfs_close_file(fd);
    return n == (int)len ? 0 : -1;
}

static int s4_rewrite(const uint8_t* buf, uint32_t len) {
    int fd = btrfs_open(S4_FILE);
    if (fd < 0) return -1;
    if (btrfs_seek(fd, 0) != 0) {
        btrfs_close_file(fd);
        return -1;
    }
    int n = btrfs_write(fd, buf, len);
    btrfs_close_file(fd);
    return n == (int)len ? 0 : -1;
}

static int s4_verify_originals(void) {
    static const char hello[] = "NovaT btrfs fixture v1\n";
    static const char readme[] = "nested readme from the btrfs fixture\n";

    if (s4_read_whole("/disk/hello.txt", s4_read_buf, S4_BUF_SIZE) !=
            sizeof(hello) - 1 ||
        memcmp(s4_read_buf, hello, sizeof(hello) - 1) != 0) {
        return 0;
    }
    if (s4_read_whole("/disk/docs/readme.txt", s4_read_buf, S4_BUF_SIZE) !=
            sizeof(readme) - 1 ||
        memcmp(s4_read_buf, readme, sizeof(readme) - 1) != 0) {
        return 0;
    }
    if (s4_read_whole("/disk/big.bin", s4_read_buf, S4_BUF_SIZE) != 12288) {
        return 0;
    }
    for (uint32_t i = 0; i < 12288; i++) {
        if (s4_read_buf[i] != (uint8_t)((i * 7u + 3u) & 0xFFu)) return 0;
    }
    if (s4_read_whole("/disk/sparse.bin", s4_read_buf, S4_BUF_SIZE) != 8192) {
        return 0;
    }
    for (uint32_t i = 0; i < 4096; i++) {
        if (s4_read_buf[i] != (uint8_t)((i * 11u + 5u) & 0xFFu)) return 0;
    }
    for (uint32_t i = 4096; i < 8192; i++) {
        if (s4_read_buf[i] != 0) return 0;
    }
    return 1;
}

static int s4_begin_cycle(void) {
    if (s4_mount() != 0) {
        s4_result("mount read-write", 0);
        return 0;
    }
    s4_result("mount read-write", 1);
    s4_result("originals intact", s4_verify_originals());
    return 1;
}

static void s4_cycle(uint32_t phase) {
    if (phase == 1) {
        if (!s4_begin_cycle()) return;
        s4_fill_pattern(s4_expect_buf, S4_A_LEN, 11, 3);
        if (s4_create_and_write(s4_expect_buf, S4_A_LEN) != 0) {
            s4_result("create A", 0);
            s4_unmount();
            return;
        }
        s4_result("create A", 1);
        s4_result("fsync A", btrfs_sync() == 0);
        s4_result("read back A", s4_content_matches(s4_expect_buf, S4_A_LEN));
        s4_unmount();
        return;
    }

    if (phase == 2) {
        if (s4_mount() != 0) {
            s4_result("mount after reboot", 0);
            return;
        }
        s4_fill_pattern(s4_expect_buf, S4_A_LEN, 11, 3);
        s4_result("create survived reboot",
                  s4_content_matches(s4_expect_buf, S4_A_LEN));

        s4_fill_pattern(s4_expect_buf, S4_B_LEN, 13, 7);
        if (s4_rewrite(s4_expect_buf, S4_B_LEN) != 0) {
            s4_result("update B", 0);
            s4_unmount();
            return;
        }
        s4_result("update B", 1);
        s4_result("fsync B", btrfs_sync() == 0);
        s4_result("read back B", s4_content_matches(s4_expect_buf, S4_B_LEN));
        s4_result("originals intact", s4_verify_originals());
        s4_unmount();
        return;
    }

    if (s4_mount() != 0) {
        s4_result("mount after update", 0);
        return;
    }
    s4_fill_pattern(s4_expect_buf, S4_B_LEN, 13, 7);
    s4_result("update survived reboot",
              s4_content_matches(s4_expect_buf, S4_B_LEN));
    s4_result("originals intact", s4_verify_originals());
    s4_unmount();
}

/* Phase 1 of scenarios 2-4 first commits A normally, then stages B with the
 * requested interruption. Phase 2 verifies the recovered state. */
static int s4_stage_after_a(uint32_t scenario) {
    if (!s4_begin_cycle()) return 0;

    s4_fill_pattern(s4_expect_buf, S4_A_LEN, 11, 3);
    if (s4_create_and_write(s4_expect_buf, S4_A_LEN) != 0) {
        s4_result("create A", 0);
        return 0;
    }
    s4_result("create A", 1);
    s4_result("fsync A", btrfs_sync() == 0);
    s4_result("read back A", s4_content_matches(s4_expect_buf, S4_A_LEN));

    s4_fill_pattern(s4_expect_buf, S4_B_LEN, 13, 7);
    if (scenario == S4_SCENARIO_CRASH_BEFORE) {
        btrfs_data_crash_set_commit_mode(BTRFS_JOURNAL_CRASH_BEFORE_COMMIT);
        int rc = s4_rewrite(s4_expect_buf, S4_B_LEN);
        /* The commit hook halts inside the transaction; reaching this point
         * means the interruption was not injected. */
        btrfs_data_crash_set_commit_mode(1);
        s4_result("interrupt before commit", 0);
        (void)rc;
        return 0;
    }

    btrfs_data_crash_set_commit_mode(0);  /* commit without applying */
    int rc = s4_rewrite(s4_expect_buf, S4_B_LEN);
    btrfs_data_crash_set_commit_mode(1);
    if (rc != 0) {
        s4_result("stage B at commit point", 0);
        return 0;
    }
    s4_result("stage B at commit point", 1);
    serial_puts("[btrfs-storage-crash-test] CRASH_AFTER_COMMIT\n");
    s4_halt();
}

static void s4_crash_recovery(uint32_t scenario) {
    if (s4_mount() != 0) {
        s4_result("mount after crash", 0);
        return;
    }

    if (scenario == S4_SCENARIO_CRASH_AFTER) {
        s4_fill_pattern(s4_expect_buf, S4_B_LEN, 13, 7);
        s4_result("committed update replayed",
                  s4_content_matches(s4_expect_buf, S4_B_LEN));
    } else {
        s4_fill_pattern(s4_expect_buf, S4_A_LEN, 11, 3);
        s4_result("previous data survived",
                  s4_content_matches(s4_expect_buf, S4_A_LEN));
    }
    s4_result("originals intact", s4_verify_originals());
    s4_unmount();
}

static void s4_bad_superblock(void) {
    int rc = s4_mount();
    s4_result("corrupt superblock rejected", rc != 0);
    s4_result("filesystem not mounted", btrfs_fs.mounted == 0);
}

static void s4_bad_data(uint32_t phase) {
    if (phase == 1) {
        if (!s4_begin_cycle()) return;
        s4_fill_pattern(s4_expect_buf, S4_A_LEN, 11, 3);
        if (s4_create_and_write(s4_expect_buf, S4_A_LEN) != 0) {
            s4_result("create A", 0);
            s4_unmount();
            return;
        }
        s4_result("create A", 1);
        s4_result("fsync A", btrfs_sync() == 0);
        s4_result("read back A", s4_content_matches(s4_expect_buf, S4_A_LEN));
        serial_puts("[btrfs-storage-crash-test] READY_FOR_CORRUPTION\n");
        s4_halt();
    }

    if (s4_mount() != 0) {
        s4_result("mount after data corruption", 0);
        return;
    }
    s4_result("mount after data corruption", 1);
    s4_result("data checksum rejection",
              s4_read_whole(S4_FILE, s4_read_buf, S4_BUF_SIZE) == 0xFFFFFFFFu);
    s4_result("unrelated file still readable", s4_verify_originals());
    s4_unmount();
}

static void s4_bad_tree(void) {
    int rc = s4_mount();
    s4_result("corrupt tree rejected", rc != 0);
    s4_result("filesystem not mounted", btrfs_fs.mounted == 0);
}

void btrfs_crash_selftest_run(void) {
    serial_puts("[btrfs-storage-crash-test] start\n");
    s4_failures = 0;

    s4_control_t control;
    if (s4_load_control(&control) != 0) {
        serial_puts("[btrfs-storage-crash-test] control block not found "
                    "FAIL\n");
        serial_puts("[btrfs-storage-crash-test] FAIL\n");
        return;
    }
    serial_printf("[btrfs-storage-crash-test] scenario=%u phase=%u "
                  "device=%s\n", control.scenario, control.phase, s4_device);

    switch (control.scenario) {
    case S4_SCENARIO_CYCLE:
        s4_cycle(control.phase);
        break;
    case S4_SCENARIO_CRASH_BEFORE:
    case S4_SCENARIO_CRASH_AFTER:
    case S4_SCENARIO_TORN_HEADER:
        if (control.phase == 1) {
            s4_stage_after_a(control.scenario);
        } else {
            s4_crash_recovery(control.scenario);
        }
        break;
    case S4_SCENARIO_BAD_SUPERBLOCK:
        s4_bad_superblock();
        break;
    case S4_SCENARIO_BAD_DATA:
        s4_bad_data(control.phase);
        break;
    case S4_SCENARIO_BAD_TREE:
        s4_bad_tree();
        break;
    default:
        s4_result("known scenario", 0);
        break;
    }

    s4_unmount();

    if (s4_failures == 0) {
        serial_puts("[btrfs-storage-crash-test] PASS\n");
    } else {
        serial_printf("[btrfs-storage-crash-test] FAIL (%d failure(s))\n",
                      s4_failures);
    }
}

#endif /* STORAGE_CRASH_TEST */
