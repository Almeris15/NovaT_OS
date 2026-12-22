/* S3 Btrfs data-path self-test.
 *
 * Runs only in the BTRFS_DATA_TEST profile against the writable fixture
 * (label NOVATBTRFSDATA).
 *
 * Boot 1 creates a file, writes pattern A, fsyncs and verifies it, then stages
 * pattern B and stops exactly at the journal commit point without applying it.
 * The host kills QEMU and checks that the on-disk tree still describes A.
 *
 * Boot 2 replays the committed B transaction, appends pattern C, truncates the
 * file, remounts, and then exercises the A1 range path: a 1 MiB file with an
 * offset overwrite, a truncation and an append, an 8 MiB file that is truncated
 * and unlinked, a persistent 12 MiB file above the old 8 MiB cap, and a 192 KiB
 * file whose last chunk is staged at the journal commit point before halting.
 *
 * Boot 3 replays the staged chunk and verifies every file. Boot 4 is a cold
 * boot that must see the same data and checksums.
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
#define DATA_LARGE_FILE "/disk/s3large.bin"
#define DATA_HUGE_FILE "/disk/s3huge.bin"
#define DATA_MEGA_FILE "/disk/s3mega.bin"
#define DATA_STAGED_FILE "/disk/s3staged.bin"
#define DATA_MARKER "/disk/s3done"
#define DATA_MARKER2 "/disk/s3done2"
#define DATA_BUF_SIZE 16384u
#define DATA_CHUNK 65536u

#define DATA_A_LEN 8192u
#define DATA_B_LEN 8192u
#define DATA_C_LEN 4096u
#define DATA_FINAL_LEN 10240u

#define DATA_LARGE_LEN (1024u * 1024u)
#define DATA_LARGE_OVERWRITE (0x40000u)
#define DATA_LARGE_OVERWRITE_LEN 5120u
#define DATA_LARGE_TRUNC_LEN (700u * 1024u)
#define DATA_LARGE_APPEND_LEN (100u * 1024u)
#define DATA_LARGE_FINAL_LEN (DATA_LARGE_TRUNC_LEN + DATA_LARGE_APPEND_LEN)

#define DATA_HUGE_LEN (8u * 1024u * 1024u)
#define DATA_HUGE_FINAL_LEN (5u * 1024u * 1024u)
/* Persistent file above the old 8 MiB cap: 12 MiB with 128 KiB extents. */
#define DATA_MEGA_LEN (12u * 1024u * 1024u)

#define DATA_STAGED_CHUNK DATA_CHUNK
#define DATA_STAGED_APPLIED (2u * DATA_STAGED_CHUNK)
#define DATA_STAGED_LEN (3u * DATA_STAGED_CHUNK)

extern void btrfs_data_test_set_commit_apply(int apply);

static int data_failures;
static char data_device[BLOCK_NAME_MAX];
static uint8_t data_read_buf[DATA_BUF_SIZE];
static uint8_t data_chunk_buf[DATA_CHUNK];

static void data_result(const char* name, int ok) {
    serial_printf("[btrfs-data-test] %s %s\n", name, ok ? "PASS" : "FAIL");
    if (!ok) data_failures++;
}

/* Byte at file offset `offset + i` follows (i * mul + add) at that absolute
 * offset, so a pattern written at a non-zero position is reproducible. */
static void fill_range(uint8_t* out, uint32_t length, uint64_t offset,
                       uint32_t mul, uint32_t add) {
    for (uint32_t i = 0; i < length; i++) {
        out[i] = (uint8_t)(((offset + i) * mul + add) & 0xFFu);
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

/* Write `length` bytes starting at `pos`, in DATA_CHUNK pieces. Every call is
 * one range transaction unless the range reaches beyond the chunk. */
static int write_pattern(const char* path, uint64_t pos, uint32_t length,
                         uint32_t mul, uint32_t add) {
    int fd = btrfs_open(path);
    if (fd < 0) return -1;
    if (btrfs_seek(fd, pos) != 0) {
        btrfs_close_file(fd);
        return -1;
    }
    uint32_t done = 0;
    while (done < length) {
        uint32_t n = length - done;
        if (n > DATA_CHUNK) n = DATA_CHUNK;
        fill_range(data_chunk_buf, n, pos + done, mul, add);
        int written = btrfs_write(fd, data_chunk_buf, n);
        if (written != (int)n) {
            btrfs_close_file(fd);
            return -1;
        }
        done += n;
    }
    btrfs_close_file(fd);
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

/* Verify `length` bytes at `start` against a pattern, reading in DATA_CHUNK
 * pieces so an 8 MiB file never needs an 8 MiB buffer. */
static int check_segment(const char* path, uint64_t start, uint32_t length,
                         uint32_t mul, uint32_t add) {
    int fd = btrfs_open(path);
    if (fd < 0) {
        serial_printf("[btrfs-data-test] detail: open %s failed\n", path);
        return 0;
    }
    if (btrfs_seek(fd, start) != 0) {
        serial_printf("[btrfs-data-test] detail: seek %s to %llu failed\n",
                      path, (unsigned long long)start);
        btrfs_close_file(fd);
        return 0;
    }
    uint32_t done = 0;
    while (done < length) {
        uint32_t n = length - done;
        if (n > DATA_BUF_SIZE) n = DATA_BUF_SIZE;
        int got = btrfs_read(fd, data_read_buf, n);
        if (got != (int)n) {
            serial_printf("[btrfs-data-test] detail: read %s at %llu "
                          "returned %d of %u\n",
                          path, (unsigned long long)(start + done), got, n);
            btrfs_close_file(fd);
            return 0;
        }
        for (uint32_t i = 0; i < n; i++) {
            uint8_t want = (uint8_t)((((start + done + i) * mul) + add) & 0xFFu);
            if (data_read_buf[i] != want) {
                serial_printf("[btrfs-data-test] detail: %s offset %llu is "
                              "0x%02x, expected 0x%02x\n",
                              path, (unsigned long long)(start + done + i),
                              data_read_buf[i], want);
                btrfs_close_file(fd);
                return 0;
            }
        }
        done += n;
    }
    btrfs_close_file(fd);
    return 1;
}

static int check_file(const char* path, uint64_t expected_len) {
    btrfs_inode_item_t st;
    if (btrfs_stat(path, &st) != 0) {
        serial_printf("[btrfs-data-test] detail: stat %s failed\n", path);
        return 0;
    }
    if (st.size != expected_len) {
        serial_printf("[btrfs-data-test] detail: %s size is %llu, expected "
                      "%llu\n", path, (unsigned long long)st.size,
                      (unsigned long long)expected_len);
        return 0;
    }
    return 1;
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

static void halt_after_marker(const char* marker) {
    serial_puts(marker);
    serial_puts("\n");
    for (;;) {
        __asm__ __volatile__("hlt");
    }
}

static void phase_create_and_crash(void) {
    uint32_t len = 0;

    fill_range(data_chunk_buf, DATA_A_LEN, 0, 11, 3);
    if (create_and_write(DATA_FILE, data_chunk_buf, DATA_A_LEN) != 0) {
        data_result("write pattern A", 0);
        return;
    }
    data_result("write pattern A", 1);
    data_result("fsync A", btrfs_sync() == 0);

    if (read_whole_file(DATA_FILE, data_read_buf, DATA_BUF_SIZE, &len) == 0 &&
        len == DATA_A_LEN &&
        memcmp(data_read_buf, data_chunk_buf, DATA_A_LEN) == 0) {
        data_result("read back A", 1);
    } else {
        data_result("read back A", 0);
    }

    /* Stage pattern B and stop at the journal commit point. The on-disk tree
     * must still describe A until the next mount replays the journal. */
    fill_range(data_chunk_buf, DATA_B_LEN, 0, 13, 7);
    btrfs_data_test_set_commit_apply(0);
    int fd = btrfs_open(DATA_FILE);
    int staged = -1;
    if (fd >= 0) {
        if (btrfs_seek(fd, 0) == 0) {
            staged = btrfs_write(fd, data_chunk_buf, DATA_B_LEN);
        }
        btrfs_close_file(fd);
    }
    btrfs_data_test_set_commit_apply(1);
    if (staged != (int)DATA_B_LEN) {
        data_result("stage B at commit point", 0);
        return;
    }
    data_result("stage B at commit point", 1);

    fill_range(data_chunk_buf, DATA_A_LEN, 0, 11, 3);
    if (read_whole_file(DATA_FILE, data_read_buf, DATA_BUF_SIZE, &len) == 0 &&
        len == DATA_A_LEN &&
        memcmp(data_read_buf, data_chunk_buf, DATA_A_LEN) == 0) {
        data_result("old data survives before apply", 1);
    } else {
        data_result("old data survives before apply", 0);
    }

    halt_after_marker("[btrfs-data-test] CRASH_AFTER_COMMIT");
}

static void phase_replay_extend_and_stage(void) {
    uint32_t len = 0;

    fill_range(data_chunk_buf, DATA_B_LEN, 0, 13, 7);
    if (read_whole_file(DATA_FILE, data_read_buf, DATA_BUF_SIZE, &len) == 0 &&
        len == DATA_B_LEN &&
        memcmp(data_read_buf, data_chunk_buf, DATA_B_LEN) == 0) {
        data_result("replay after crash", 1);
    } else {
        data_result("replay after crash", 0);
    }

    if (write_pattern(DATA_FILE, DATA_B_LEN, DATA_C_LEN, 17, 9) != 0) {
        data_result("append", 0);
        return;
    }
    data_result("append", 1);
    data_result("fsync append", btrfs_sync() == 0);

    if (check_file(DATA_FILE, DATA_B_LEN + DATA_C_LEN) &&
        check_segment(DATA_FILE, DATA_B_LEN, DATA_C_LEN, 17, 9) &&
        check_segment(DATA_FILE, 0, DATA_B_LEN, 13, 7)) {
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

    if (check_file(DATA_FILE, DATA_FINAL_LEN) &&
        check_segment(DATA_FILE, 0, DATA_B_LEN, 13, 7) &&
        check_segment(DATA_FILE, DATA_B_LEN, DATA_FINAL_LEN - DATA_B_LEN,
                      17, 9)) {
        data_result("truncate read back", 1);
    } else {
        data_result("truncate read back", 0);
    }

    if (remount() != 0) {
        data_result("remount", 0);
        return;
    }
    data_result("remount", 1);
    if (check_file(DATA_FILE, DATA_FINAL_LEN) &&
        check_segment(DATA_FILE, 0, DATA_B_LEN, 13, 7) &&
        check_segment(DATA_FILE, DATA_B_LEN, DATA_FINAL_LEN - DATA_B_LEN,
                      17, 9)) {
        data_result("state after remount", 1);
    } else {
        data_result("state after remount", 0);
    }

    /* A1: 1 MiB range writes, an offset overwrite, a truncation and an
     * append, verified after every step. */
    if (btrfs_create(DATA_LARGE_FILE, 0644) != 0 ||
        write_pattern(DATA_LARGE_FILE, 0, DATA_LARGE_LEN, 7, 1) != 0) {
        data_result("large file write", 0);
    } else {
        data_result("large file write", 1);
    }
    data_result("large file read back",
                check_file(DATA_LARGE_FILE, DATA_LARGE_LEN) &&
                check_segment(DATA_LARGE_FILE, 0, DATA_LARGE_LEN, 7, 1));

    if (write_pattern(DATA_LARGE_FILE, DATA_LARGE_OVERWRITE,
                      DATA_LARGE_OVERWRITE_LEN, 13, 5) != 0) {
        data_result("large offset overwrite", 0);
    } else {
        data_result("large offset overwrite", 1);
    }
    data_result("large overwrite read back",
                check_file(DATA_LARGE_FILE, DATA_LARGE_LEN) &&
                check_segment(DATA_LARGE_FILE, 0, DATA_LARGE_OVERWRITE, 7, 1) &&
                check_segment(DATA_LARGE_FILE, DATA_LARGE_OVERWRITE,
                              DATA_LARGE_OVERWRITE_LEN, 13, 5) &&
                check_segment(DATA_LARGE_FILE,
                              DATA_LARGE_OVERWRITE + DATA_LARGE_OVERWRITE_LEN,
                              DATA_LARGE_LEN - DATA_LARGE_OVERWRITE -
                                  DATA_LARGE_OVERWRITE_LEN,
                              7, 1));

    if (btrfs_truncate(DATA_LARGE_FILE, DATA_LARGE_TRUNC_LEN) != 0) {
        data_result("large truncate", 0);
    } else {
        data_result("large truncate", 1);
    }
    data_result("large truncate read back",
                check_file(DATA_LARGE_FILE, DATA_LARGE_TRUNC_LEN) &&
                check_segment(DATA_LARGE_FILE,
                              DATA_LARGE_OVERWRITE + DATA_LARGE_OVERWRITE_LEN,
                              DATA_LARGE_TRUNC_LEN - DATA_LARGE_OVERWRITE -
                                  DATA_LARGE_OVERWRITE_LEN,
                              7, 1));

    if (write_pattern(DATA_LARGE_FILE, DATA_LARGE_TRUNC_LEN,
                      DATA_LARGE_APPEND_LEN, 17, 9) != 0) {
        data_result("large append", 0);
    } else {
        data_result("large append", 1);
    }
    data_result("large final read back",
                check_file(DATA_LARGE_FILE, DATA_LARGE_FINAL_LEN) &&
                check_segment(DATA_LARGE_FILE, DATA_LARGE_TRUNC_LEN,
                              DATA_LARGE_APPEND_LEN, 17, 9) &&
                check_segment(DATA_LARGE_FILE, 0, DATA_LARGE_OVERWRITE, 7, 1));

    /* A1: an 8 MiB file, truncated and unlinked. */
    if (btrfs_create(DATA_HUGE_FILE, 0644) != 0 ||
        write_pattern(DATA_HUGE_FILE, 0, DATA_HUGE_LEN, 11, 3) != 0) {
        data_result("huge file write", 0);
    } else {
        data_result("huge file write", 1);
    }
    data_result("huge file read back",
                check_file(DATA_HUGE_FILE, DATA_HUGE_LEN) &&
                check_segment(DATA_HUGE_FILE, 0, DATA_HUGE_LEN, 11, 3));

    if (btrfs_truncate(DATA_HUGE_FILE, DATA_HUGE_FINAL_LEN) != 0) {
        data_result("huge truncate", 0);
    } else {
        data_result("huge truncate", 1);
    }
    data_result("huge truncate read back",
                check_file(DATA_HUGE_FILE, DATA_HUGE_FINAL_LEN) &&
                check_segment(DATA_HUGE_FILE, 0, DATA_HUGE_FINAL_LEN, 11, 3));

    if (btrfs_unlink(DATA_HUGE_FILE) != 0) {
        data_result("huge unlink", 0);
    } else {
        data_result("huge unlink", 1);
    }
    data_result("huge unlink verified", !path_exists(DATA_HUGE_FILE));

    /* F3: a persistent file above the old 8 MiB cap. The host verifies its
     * exact bytes and per-sector checksums after every boot. */
    if (btrfs_create(DATA_MEGA_FILE, 0644) != 0 ||
        write_pattern(DATA_MEGA_FILE, 0, DATA_MEGA_LEN, 23, 11) != 0) {
        data_result("mega file write", 0);
    } else {
        data_result("mega file write", 1);
    }
    data_result("mega file read back",
                check_file(DATA_MEGA_FILE, DATA_MEGA_LEN) &&
                check_segment(DATA_MEGA_FILE, 0, 65536, 23, 11) &&
                check_segment(DATA_MEGA_FILE, DATA_MEGA_LEN - 65536, 65536,
                              23, 11));

    data_result("originals intact", verify_originals());

    /* Marker for boot 3, applied before the staged crash point. */
    data_result("create marker", btrfs_create(DATA_MARKER, 0644) == 0);

    /* A1: a multi-chunk file whose last chunk is staged at the commit point.
     * The host verifies that only the two applied chunks reached the disk. */
    if (btrfs_create(DATA_STAGED_FILE, 0644) != 0 ||
        write_pattern(DATA_STAGED_FILE, 0, DATA_STAGED_APPLIED, 19, 7) != 0) {
        data_result("staged prefix write", 0);
    } else {
        data_result("staged prefix write", 1);
    }
    data_result("staged prefix read back",
                check_file(DATA_STAGED_FILE, DATA_STAGED_APPLIED) &&
                check_segment(DATA_STAGED_FILE, 0, DATA_STAGED_APPLIED, 19, 7));

    btrfs_data_test_set_commit_apply(0);
    int fd = btrfs_open(DATA_STAGED_FILE);
    int staged = -1;
    if (fd >= 0) {
        if (btrfs_seek(fd, DATA_STAGED_APPLIED) == 0) {
            fill_range(data_chunk_buf, DATA_STAGED_CHUNK, DATA_STAGED_APPLIED,
                       19, 7);
            staged = btrfs_write(fd, data_chunk_buf, DATA_STAGED_CHUNK);
        }
        btrfs_close_file(fd);
    }
    btrfs_data_test_set_commit_apply(1);
    if (staged != (int)DATA_STAGED_CHUNK) {
        data_result("stage last chunk", 0);
        return;
    }
    data_result("stage last chunk", 1);

    halt_after_marker("[btrfs-data-test] CRASH_BETWEEN_CHUNKS");
}

static void phase_replay_staged(void) {
    data_result("staged replay read back",
                check_file(DATA_STAGED_FILE, DATA_STAGED_LEN) &&
                check_segment(DATA_STAGED_FILE, 0, DATA_STAGED_LEN, 19, 7));
    data_result("large after replay",
                check_file(DATA_LARGE_FILE, DATA_LARGE_FINAL_LEN) &&
                check_segment(DATA_LARGE_FILE, 0, DATA_LARGE_OVERWRITE, 7, 1) &&
                check_segment(DATA_LARGE_FILE, DATA_LARGE_OVERWRITE,
                              DATA_LARGE_OVERWRITE_LEN, 13, 5) &&
                check_segment(DATA_LARGE_FILE, DATA_LARGE_TRUNC_LEN,
                              DATA_LARGE_APPEND_LEN, 17, 9));
    data_result("mega after replay",
                check_file(DATA_MEGA_FILE, DATA_MEGA_LEN) &&
                check_segment(DATA_MEGA_FILE, 0, 65536, 23, 11) &&
                check_segment(DATA_MEGA_FILE, DATA_MEGA_LEN - 65536, 65536,
                              23, 11));
    data_result("marker present", path_exists(DATA_MARKER));
    data_result("originals intact", verify_originals());
    data_result("create final marker", btrfs_create(DATA_MARKER2, 0644) == 0);
}

static void phase_verify_final(void) {
    data_result("final content after cold boot",
                check_file(DATA_FILE, DATA_FINAL_LEN) &&
                check_segment(DATA_FILE, 0, DATA_B_LEN, 13, 7) &&
                check_segment(DATA_FILE, DATA_B_LEN,
                              DATA_FINAL_LEN - DATA_B_LEN, 17, 9));
    data_result("large final after cold boot",
                check_file(DATA_LARGE_FILE, DATA_LARGE_FINAL_LEN) &&
                check_segment(DATA_LARGE_FILE, DATA_LARGE_OVERWRITE,
                              DATA_LARGE_OVERWRITE_LEN, 13, 5) &&
                check_segment(DATA_LARGE_FILE, DATA_LARGE_TRUNC_LEN,
                              DATA_LARGE_APPEND_LEN, 17, 9));
    data_result("staged final after cold boot",
                check_file(DATA_STAGED_FILE, DATA_STAGED_LEN) &&
                check_segment(DATA_STAGED_FILE, 0, DATA_STAGED_LEN, 19, 7));
    data_result("huge file removed", !path_exists(DATA_HUGE_FILE));
    data_result("mega final after cold boot",
                check_file(DATA_MEGA_FILE, DATA_MEGA_LEN) &&
                check_segment(DATA_MEGA_FILE, 0, 65536, 23, 11) &&
                check_segment(DATA_MEGA_FILE, DATA_MEGA_LEN - 65536, 65536,
                              23, 11));
    data_result("marker present", path_exists(DATA_MARKER));
    data_result("final marker present", path_exists(DATA_MARKER2));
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

    if (path_exists(DATA_MARKER2)) {
        phase_verify_final();
    } else if (path_exists(DATA_MARKER)) {
        phase_replay_staged();
    } else if (path_exists(DATA_FILE)) {
        phase_replay_extend_and_stage();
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
