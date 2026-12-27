/*
 * F3 Btrfs benchmark task.
 *
 * Runs only in the BTRFS_BENCH_TEST profile against a disposable writable
 * fixture (label NOVATBTRFSBENCH). It is launched as a kernel task after the
 * scheduler starts, so the 100 Hz PIT/LAPIC tick is available for latency and
 * throughput measurements:
 *   * metadata create/unlink latency (one transaction per operation);
 *   * small-write commit latency (one 4 KiB transaction per write);
 *   * 1 MiB sequential write throughput (16 x 64 KiB data chunks/commits);
 *   * warm and cold read throughput (64 KiB reads; cold clears tree and block
 *     caches first);
 *   * unlink latency for a file with allocated data extents.
 *
 * The host harness parses the metric markers, records TCG results, and runs
 * the same profile under KVM when the host exposes a usable /dev/kvm.
 */

#include <stdint.h>
#include <stddef.h>
#include <drivers/block.h>
#include <drivers/block_cache.h>
#include <drivers/serial.h>
#include <drivers/timer.h>
#include <fs/btrfs.h>
#include <fs/btrfs_tree.h>
#include <fs/btrfs_selftest.h>
#include <lib/string.h>

#if defined(BTRFS_BENCH_TEST) && BTRFS_BENCH_TEST

#define BENCH_LABEL       "NOVATBTRFSBENCH"
#define BENCH_META_OPS    8
#define BENCH_COMMIT_OPS  8
#define BENCH_BUF_SIZE    65536u
#define BENCH_FILE_BYTES  (16u * BENCH_BUF_SIZE)

static uint8_t bench_buf[BENCH_BUF_SIZE];
static uint8_t bench_super[BTRFS_SUPER_INFO_SIZE];
static char bench_device[BLOCK_NAME_MAX];
static int bench_failures;

static const char* const bench_meta_names[BENCH_META_OPS] = {
    "/disk/bench_m0", "/disk/bench_m1", "/disk/bench_m2",
    "/disk/bench_m3", "/disk/bench_m4", "/disk/bench_m5",
    "/disk/bench_m6", "/disk/bench_m7",
};

static void bench_fill(uint8_t* out, uint32_t length, uint64_t offset) {
    for (uint32_t i = 0; i < length; i++) {
        out[i] = (uint8_t)((((offset + i) * 7u) + 3u) & 0xFFu);
    }
}

static int bench_verify(const uint8_t* data, uint32_t length,
                        uint64_t offset) {
    for (uint32_t i = 0; i < length; i++) {
        if (data[i] != (uint8_t)((((offset + i) * 7u) + 3u) & 0xFFu)) {
            return 0;
        }
    }
    return 1;
}

static int bench_find_fixture(void) {
    int devices = block_get_count();
    for (int i = 0; i < devices; i++) {
        const char* device = block_get_name(i);
        if (!device) continue;
        int ok = 1;
        for (uint32_t sector = 0; sector < BTRFS_SUPER_INFO_SIZE / 512;
             sector++) {
            if (block_read(device,
                           (uint32_t)(BTRFS_SUPER_INFO_OFFSET / 512) + sector,
                           1, bench_super + sector * 512) != 1) {
                ok = 0;
                break;
            }
        }
        if (!ok) continue;
        if (memcmp(bench_super + 0x40, BTRFS_MAGIC, BTRFS_MAGIC_LEN) != 0) {
            continue;
        }
        const char* label = (const char*)bench_super +
                            BTRFS_SUPER_LABEL_OFFSET;
        if (strncmp(label, BENCH_LABEL, strlen(BENCH_LABEL)) != 0) continue;
        strncpy(bench_device, device, sizeof(bench_device) - 1);
        bench_device[sizeof(bench_device) - 1] = '\0';
        return 1;
    }
    return 0;
}

static void bench_report(const char* name, uint32_t ops, uint64_t bytes,
                         uint64_t ticks) {
    serial_printf("[btrfs-bench] metric name=%s ops=%u bytes=%llu "
                  "ticks=%llu\n",
                  name, ops, (unsigned long long)bytes,
                  (unsigned long long)ticks);
}

static void bench_result(const char* name, int ok) {
    serial_printf("[btrfs-bench] %s %s\n", name, ok ? "PASS" : "FAIL");
    if (!ok) bench_failures++;
}

static void bench_fail(const char* stage) {
    serial_printf("[btrfs-bench] detail: %s failed\n", stage);
    bench_result("operations", 0);
}

void btrfs_bench_task(void) {
    serial_puts("[btrfs-bench] start\n");
    bench_failures = 0;

    if (!bench_find_fixture()) {
        bench_fail("fixture discovery");
        serial_puts("[btrfs-bench] FAIL\n");
        for (;;) timer_sleep_ms(1000);
    }
    serial_printf("[btrfs-bench] fixture device=%s\n", bench_device);
    btrfs_set_mount_path("/disk");
    if (btrfs_mount_rw(bench_device) != 0) {
        bench_fail("mount read-write");
        serial_puts("[btrfs-bench] FAIL\n");
        for (;;) timer_sleep_ms(1000);
    }
    bench_result("mount", 1);

    /* Metadata create/unlink latency: one journaled transaction each. */
    uint64_t t0 = timer_get_ticks();
    int ok = 1;
    for (uint32_t i = 0; i < BENCH_META_OPS; i++) {
        if (btrfs_create(bench_meta_names[i], 0644) != 0) ok = 0;
    }
    uint64_t t1 = timer_get_ticks();
    for (uint32_t i = 0; i < BENCH_META_OPS; i++) {
        if (btrfs_unlink(bench_meta_names[i]) != 0) ok = 0;
    }
    uint64_t t2 = timer_get_ticks();
    bench_report("meta-create", BENCH_META_OPS, 0, t1 - t0);
    bench_report("meta-unlink", BENCH_META_OPS, 0, t2 - t1);
    bench_result("metadata operations", ok);

    /* Small 4 KiB write commit latency. */
    const char* commit_path = "/disk/bench_commit.bin";
    if (btrfs_create(commit_path, 0644) != 0) {
        bench_fail("commit file create");
    } else {
        int fd = btrfs_open(commit_path);
        if (fd < 0) {
            bench_fail("commit file open");
        } else {
            bench_fill(bench_buf, 4096, 0);
            ok = 1;
            t0 = timer_get_ticks();
            for (uint32_t i = 0; i < BENCH_COMMIT_OPS; i++) {
                if (btrfs_seek(fd, 0) != 0 ||
                    btrfs_write(fd, bench_buf, 4096) != 4096) {
                    ok = 0;
                }
            }
            t1 = timer_get_ticks();
            btrfs_close_file(fd);
            bench_report("commit-4k", BENCH_COMMIT_OPS, BENCH_COMMIT_OPS * 4096,
                         t1 - t0);
            bench_result("small write commits", ok);
        }
        if (btrfs_unlink(commit_path) != 0) bench_failures++;
    }

    /* 1 MiB sequential write: 16 x 64 KiB chunks, each one transaction. */
    const char* data_path = "/disk/bench_data.bin";
    ok = btrfs_create(data_path, 0644) == 0;
    int fd = ok ? btrfs_open(data_path) : -1;
    if (fd < 0) {
        bench_fail("data file create/open");
    } else {
        t0 = timer_get_ticks();
        for (uint32_t i = 0; i < 16; i++) {
            uint64_t offset = (uint64_t)i * BENCH_BUF_SIZE;
            bench_fill(bench_buf, BENCH_BUF_SIZE, offset);
            if (btrfs_seek(fd, offset) != 0 ||
                btrfs_write(fd, bench_buf, BENCH_BUF_SIZE) !=
                    (int)BENCH_BUF_SIZE) {
                ok = 0;
            }
        }
        t1 = timer_get_ticks();
        btrfs_close_file(fd);
        if (btrfs_sync() != 0) ok = 0;
        bench_report("write-1m", 16, BENCH_FILE_BYTES, t1 - t0);
        bench_result("1 MiB write", ok);
    }

    /* Warm read. */
    fd = btrfs_open(data_path);
    if (fd < 0) {
        bench_fail("warm read open");
    } else {
        ok = 1;
        t0 = timer_get_ticks();
        for (uint32_t i = 0; i < 16; i++) {
            uint64_t offset = (uint64_t)i * BENCH_BUF_SIZE;
            if (btrfs_seek(fd, offset) != 0 ||
                btrfs_read(fd, bench_buf, BENCH_BUF_SIZE) !=
                    (int)BENCH_BUF_SIZE ||
                !bench_verify(bench_buf, BENCH_BUF_SIZE, offset)) {
                ok = 0;
            }
        }
        t1 = timer_get_ticks();
        btrfs_close_file(fd);
        bench_report("read-warm-1m", 16, BENCH_FILE_BYTES, t1 - t0);
        bench_result("1 MiB warm read", ok);
    }

    /* Cold read after dropping the tree and block caches. */
    btrfs_tree_cache_reset();
    block_cache_invalidate(bench_device);
    fd = btrfs_open(data_path);
    if (fd < 0) {
        bench_fail("cold read open");
    } else {
        ok = 1;
        t0 = timer_get_ticks();
        for (uint32_t i = 0; i < 16; i++) {
            uint64_t offset = (uint64_t)i * BENCH_BUF_SIZE;
            if (btrfs_seek(fd, offset) != 0 ||
                btrfs_read(fd, bench_buf, BENCH_BUF_SIZE) !=
                    (int)BENCH_BUF_SIZE ||
                !bench_verify(bench_buf, BENCH_BUF_SIZE, offset)) {
                ok = 0;
            }
        }
        t1 = timer_get_ticks();
        btrfs_close_file(fd);
        bench_report("read-cold-1m", 16, BENCH_FILE_BYTES, t1 - t0);
        bench_result("1 MiB cold read", ok);
    }

    /* Unlink the populated file to measure extent-freeing commit latency. */
    t0 = timer_get_ticks();
    ok = btrfs_unlink(data_path) == 0;
    t1 = timer_get_ticks();
    bench_report("unlink-1m", 1, BENCH_FILE_BYTES, t1 - t0);
    bench_result("1 MiB unlink", ok);

    btrfs_fs.mounted = 0;
    btrfs_fs.writable = 0;
    btrfs_tree_cache_reset();
    block_cache_invalidate(bench_device);

    if (bench_failures == 0) {
        serial_puts("[btrfs-bench] PASS\n");
    } else {
        serial_printf("[btrfs-bench] FAIL (%d failure(s))\n",
                      bench_failures);
    }
    for (;;) timer_sleep_ms(1000);
}

#else

void btrfs_bench_task(void) {
}

#endif /* BTRFS_BENCH_TEST */
