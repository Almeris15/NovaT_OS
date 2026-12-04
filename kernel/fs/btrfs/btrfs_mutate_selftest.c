/* S2 Btrfs tree-mutation self-test.
 *
 * Runs only in the BTRFS_MUTATE_TEST profile against the writable fixture
 * (label NOVATBTRFSMUT). The first boot creates a directory and a set of files,
 * renames one entry, unlinks another, forces a leaf split, remounts the same
 * image and verifies the persisted state. The second cold boot verifies the
 * state again, unlinks the files to force a merge/repack, remounts, and creates
 * one more entry. The S0 fixture files must stay readable throughout.
 */

#include <stdint.h>
#include <stddef.h>
#include <drivers/block.h>
#include <drivers/serial.h>
#include <fs/btrfs.h>
#include <fs/btrfs_tree.h>
#include <fs/btrfs_selftest.h>
#include <lib/string.h>

#if defined(BTRFS_MUTATE_TEST) && BTRFS_MUTATE_TEST

#define MUT_FIXTURE_LABEL "NOVATBTRFSMUT"
#define MUT_FILE_COUNT 12
#define MUT_BUFFER_SIZE 16384

static int mutate_failures;
static char mutate_device[BLOCK_NAME_MAX];

static void mutate_result(const char* name, int ok) {
    serial_printf("[btrfs-mutate-test] %s %s\n", name, ok ? "PASS" : "FAIL");
    if (!ok) mutate_failures++;
}

static const char* find_mutate_fixture(void) {
    static uint8_t raw[BTRFS_SUPER_INFO_SIZE];

    int devices = block_get_count();
    for (int i = 0; i < devices; i++) {
        const char* device = block_get_name(i);
        if (!device) continue;
        int ok = 1;
        for (uint32_t sector = 0; sector < BTRFS_SUPER_INFO_SIZE / 512; sector++) {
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
        if (strncmp(label, MUT_FIXTURE_LABEL,
                    strlen(MUT_FIXTURE_LABEL)) != 0) {
            continue;
        }
        strncpy(mutate_device, device, sizeof(mutate_device) - 1);
        mutate_device[sizeof(mutate_device) - 1] = '\0';
        return mutate_device;
    }
    return NULL;
}

static int path_exists(const char* path) {
    uint64_t inode = 0;
    return btrfs_resolve_path(path, &inode) == 0;
}

static int path_is_dir(const char* path) {
    btrfs_inode_item_t st;
    return btrfs_stat(path, &st) == 0 && (st.mode & 0xF000) == 0x4000;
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

static void file_name(char* out, size_t size, int index) {
    out[0] = 'f';
    out[1] = (char)('0' + (index / 10) % 10);
    out[2] = (char)('0' + index % 10);
    out[3] = '\0';
    (void)size;
}

static int remount(void) {
    btrfs_fs.mounted = 0;
    btrfs_fs.writable = 0;
    btrfs_tree_cache_reset();
    return btrfs_mount_rw(mutate_device);
}

static int verify_originals(void) {
    static uint8_t buffer[MUT_BUFFER_SIZE];
    static const char hello[] = "NovaT btrfs fixture v1\n";
    static const char readme[] = "nested readme from the btrfs fixture\n";

    uint32_t len = 0;
    if (read_whole_file("/disk/hello.txt", buffer, sizeof(buffer), &len) != 0 ||
        len != sizeof(hello) - 1 || memcmp(buffer, hello, sizeof(hello) - 1) != 0) {
        return 0;
    }
    if (read_whole_file("/disk/docs/readme.txt", buffer, sizeof(buffer), &len) != 0 ||
        len != sizeof(readme) - 1 ||
        memcmp(buffer, readme, sizeof(readme) - 1) != 0) {
        return 0;
    }
    if (read_whole_file("/disk/big.bin", buffer, sizeof(buffer), &len) != 0 ||
        len != 12288) {
        return 0;
    }
    for (uint32_t i = 0; i < 12288; i++) {
        if (buffer[i] != (uint8_t)((i * 7u + 3u) & 0xFFu)) return 0;
    }
    if (read_whole_file("/disk/sparse.bin", buffer, sizeof(buffer), &len) != 0 ||
        len != 8192) {
        return 0;
    }
    for (uint32_t i = 0; i < 4096; i++) {
        if (buffer[i] != (uint8_t)((i * 11u + 5u) & 0xFFu)) return 0;
    }
    for (uint32_t i = 4096; i < 8192; i++) {
        if (buffer[i] != 0) return 0;
    }
    return 1;
}

static int verify_created_state(void) {
    char path[128];

    if (!path_is_dir("/disk/s2dir")) return 0;
    if (!path_exists("/disk/s2dir/beta.txt")) return 0;
    if (path_exists("/disk/s2dir/alpha.txt")) return 0;
    if (path_exists("/disk/s2dir/gamma.txt")) return 0;

    for (int i = 0; i < MUT_FILE_COUNT; i++) {
        char name[8];
        file_name(name, sizeof(name), i);
        snprintf(path, sizeof(path), "/disk/s2dir/%s", name);
        if (!path_exists(path)) return 0;
    }
    return verify_originals();
}

static int create_if_missing(const char* path, uint32_t mode) {
    if (path_exists(path)) return 0;
    return btrfs_create(path, mode);
}

static void phase_create(void) {
    char path[128];

    if (!path_is_dir("/disk/s2dir")) {
        if (btrfs_mkdir("/disk/s2dir", 0755) != 0) {
            mutate_result("mkdir s2dir", 0);
            return;
        }
    }
    mutate_result("mkdir s2dir", 1);

    if (create_if_missing("/disk/s2dir/alpha.txt", 0644) != 0) {
        mutate_result("create alpha", 0);
        return;
    }
    mutate_result("create alpha", 1);

    if (!path_exists("/disk/s2dir/beta.txt")) {
        if (btrfs_rename("/disk/s2dir/alpha.txt", "/disk/s2dir/beta.txt") != 0) {
            mutate_result("rename alpha -> beta", 0);
            return;
        }
    }
    mutate_result("rename alpha -> beta", 1);

    if (create_if_missing("/disk/s2dir/gamma.txt", 0644) != 0) {
        mutate_result("create gamma", 0);
        return;
    }
    if (path_exists("/disk/s2dir/gamma.txt")) {
        if (btrfs_unlink("/disk/s2dir/gamma.txt") != 0) {
            mutate_result("unlink gamma", 0);
            return;
        }
    }
    mutate_result("unlink gamma", 1);

    for (int i = 0; i < MUT_FILE_COUNT; i++) {
        char name[8];
        file_name(name, sizeof(name), i);
        snprintf(path, sizeof(path), "/disk/s2dir/%s", name);
        if (create_if_missing(path, 0644) != 0) {
            mutate_result("create split files", 0);
            return;
        }
    }
    mutate_result("create split files", 1);

    if (remount() != 0) {
        mutate_result("remount after create", 0);
        return;
    }
    mutate_result("remount after create", 1);
    mutate_result("created state after remount", verify_created_state());
}

static void phase_merge(void) {
    char path[128];

    mutate_result("created state after cold boot", verify_created_state());

    for (int i = 0; i < MUT_FILE_COUNT; i++) {
        char name[8];
        file_name(name, sizeof(name), i);
        snprintf(path, sizeof(path), "/disk/s2dir/%s", name);
        if (path_exists(path) && btrfs_unlink(path) != 0) {
            mutate_result("unlink split files", 0);
            return;
        }
    }
    mutate_result("unlink split files", 1);

    if (remount() != 0) {
        mutate_result("remount after unlink", 0);
        return;
    }
    mutate_result("remount after unlink", 1);

    int gone = 1;
    for (int i = 0; i < MUT_FILE_COUNT; i++) {
        char name[8];
        file_name(name, sizeof(name), i);
        snprintf(path, sizeof(path), "/disk/s2dir/%s", name);
        if (path_exists(path)) gone = 0;
    }
    mutate_result("unlinked state after remount", gone && verify_originals());

    if (create_if_missing("/disk/s2dir/boot2.txt", 0644) != 0) {
        mutate_result("create after merge", 0);
        return;
    }
    mutate_result("create after merge", 1);

    if (remount() != 0) {
        mutate_result("final remount", 0);
        return;
    }
    mutate_result("final remount", 1);
    mutate_result("final state",
                  path_exists("/disk/s2dir/boot2.txt") &&
                  path_exists("/disk/s2dir/beta.txt") &&
                  verify_originals());
}

static void phase_verify_final(void) {
    mutate_result("final state after cold boot",
                  path_exists("/disk/s2dir/boot2.txt") &&
                  path_exists("/disk/s2dir/beta.txt") &&
                  verify_originals());
}

void btrfs_mutate_selftest_run(void) {
    serial_puts("[btrfs-mutate-test] start\n");
    mutate_failures = 0;

    const char* device = find_mutate_fixture();
    if (!device) {
        serial_puts("[btrfs-mutate-test] writable fixture not found FAIL\n");
        serial_puts("[btrfs-mutate-test] FAIL\n");
        return;
    }
    serial_printf("[btrfs-mutate-test] fixture device=%s\n", device);

    btrfs_set_mount_path("/disk");
    if (btrfs_mount_rw(device) != 0) {
        mutate_result("mount read-write", 0);
        serial_puts("[btrfs-mutate-test] FAIL\n");
        return;
    }
    mutate_result("mount read-write", 1);

    int have_files = path_exists("/disk/s2dir/f00");
    int have_final = path_exists("/disk/s2dir/boot2.txt");

    if (have_final) {
        phase_verify_final();
    } else if (have_files) {
        phase_merge();
    } else {
        phase_create();
    }

    btrfs_fs.mounted = 0;
    btrfs_fs.writable = 0;
    btrfs_tree_cache_reset();

    if (mutate_failures == 0) {
        serial_puts("[btrfs-mutate-test] PASS\n");
    } else {
        serial_printf("[btrfs-mutate-test] FAIL (%d failure(s))\n",
                      mutate_failures);
    }
}

#endif /* BTRFS_MUTATE_TEST */
