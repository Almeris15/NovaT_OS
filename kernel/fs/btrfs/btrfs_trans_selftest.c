/* S1 Btrfs journal self-test.
 *
 * Runs only in the BTRFS_TRANS_TEST profile. The harness creates a disposable
 * image with two scratch blocks filled with pattern A. The first boot commits
 * a two-entry transaction and stops exactly at the commit point, so the host
 * can kill QEMU before the entries are applied. The second boot must replay the
 * committed journal (pattern B), then a normal commit (pattern C) and an abort
 * (pattern D, discarded) exercise the remaining paths.
 *
 * The scratch blocks live inside the mixed chunk but are not referenced by any
 * tree, so the fixture stays a valid Btrfs filesystem.
 */

#include <stdint.h>
#include <stddef.h>
#include <drivers/block.h>
#include <drivers/serial.h>
#include <fs/btrfs.h>
#include <fs/btrfs_journal.h>
#include <fs/btrfs_selftest.h>
#include <lib/string.h>

#if defined(BTRFS_TRANS_TEST) && BTRFS_TRANS_TEST

#define TRANS_FIXTURE_LABEL "NOVATBTRFSJRNL"
#define SCRATCH_BLOCK_1 0x00280000ULL  /* mixed chunk + 0x80000 */
#define SCRATCH_BLOCK_2 0x00281000ULL
#define SCRATCH_BYTES   4096u

#define PATTERN_A 0x11u
#define PATTERN_B 0x5Au
#define PATTERN_C 0xC3u
#define PATTERN_D 0x7Eu

static int trans_failures;

static void trans_result(const char* name, int ok) {
    serial_printf("[btrfs-trans-test] %s %s\n", name, ok ? "PASS" : "FAIL");
    if (!ok) trans_failures++;
}

static uint8_t scratch_pattern(uint8_t seed, uint32_t index) {
    return (uint8_t)((index * 37u + seed) & 0xFFu);
}

static int read_scratch(const char* device, uint64_t physical, uint8_t seed) {
    static uint8_t buffer[SCRATCH_BYTES];
    if (block_read(device, (uint32_t)(physical / 512), SCRATCH_BYTES / 512,
                   buffer) != (int)(SCRATCH_BYTES / 512)) {
        return 0;
    }
    for (uint32_t i = 0; i < SCRATCH_BYTES; i++) {
        if (buffer[i] != scratch_pattern(seed, i)) return 0;
    }
    return 1;
}

static void fill_scratch(uint8_t* buffer, uint8_t seed) {
    for (uint32_t i = 0; i < SCRATCH_BYTES; i++) {
        buffer[i] = scratch_pattern(seed, i);
    }
}

static const char* find_trans_fixture(void) {
    static char name[BLOCK_NAME_MAX];
    static uint8_t raw[BTRFS_SUPER_INFO_SIZE];

    int devices = block_get_count();
    for (int i = 0; i < devices; i++) {
        const char* device = block_get_name(i);
        if (!device) continue;
        int ok = 1;
        for (uint32_t sector = 0; sector < BTRFS_SUPER_INFO_SIZE / 512; sector++) {
            if (block_read(device, (uint32_t)(BTRFS_SUPER_INFO_OFFSET / 512) + sector,
                           1, raw + sector * 512) != 1) {
                ok = 0;
                break;
            }
        }
        if (!ok) continue;
        if (memcmp(raw + 0x40, BTRFS_MAGIC, BTRFS_MAGIC_LEN) != 0) continue;

        const char* label = (const char*)raw + BTRFS_SUPER_LABEL_OFFSET;
        size_t len = strlen(TRANS_FIXTURE_LABEL);
        if (strncmp(label, TRANS_FIXTURE_LABEL, len) != 0) continue;

        strncpy(name, device, sizeof(name) - 1);
        name[sizeof(name) - 1] = '\0';
        return name;
    }
    return NULL;
}

static int commit_scratch(uint8_t seed, int apply) {
    static uint8_t buffer[SCRATCH_BYTES];
    fill_scratch(buffer, seed);
    if (btrfs_journal_begin() != 0) return -1;
    if (btrfs_journal_add(SCRATCH_BLOCK_1, buffer, SCRATCH_BYTES) != 0) return -1;
    if (btrfs_journal_add(SCRATCH_BLOCK_2, buffer, SCRATCH_BYTES) != 0) return -1;
    return apply ? btrfs_journal_commit() : btrfs_journal_commit_test(0);
}

void btrfs_trans_selftest_run(void) {
    serial_puts("[btrfs-trans-test] start\n");
    trans_failures = 0;

    const char* device = find_trans_fixture();
    if (!device) {
        serial_puts("[btrfs-trans-test] journal fixture not found FAIL\n");
        serial_puts("[btrfs-trans-test] FAIL\n");
        return;
    }
    serial_printf("[btrfs-trans-test] fixture device=%s\n", device);

    btrfs_set_mount_path("/disk");
    if (btrfs_mount(device) != 0) {
        trans_result("mount", 0);
        serial_puts("[btrfs-trans-test] FAIL\n");
        return;
    }
    trans_result("mount", 1);

    int state = btrfs_journal_state();

    if (state == BTRFS_JOURNAL_STATE_APPLIED) {
        /* Second boot: mount replayed the committed transaction. Boot 2
         * replays pattern B; the torn-header recovery boot replays C. */
        uint8_t expected = (btrfs_journal_sequence() <= 2) ? PATTERN_B
                                                            : PATTERN_C;
        trans_result("replay after crash",
                     read_scratch(device, SCRATCH_BLOCK_1, expected) &&
                     read_scratch(device, SCRATCH_BLOCK_2, expected));

        if (commit_scratch(PATTERN_C, 1) != 0) {
            trans_result("commit", 0);
        } else {
            trans_result("commit", read_scratch(device, SCRATCH_BLOCK_1, PATTERN_C) &&
                                   read_scratch(device, SCRATCH_BLOCK_2, PATTERN_C));
        }

        static uint8_t discarded[SCRATCH_BYTES];
        fill_scratch(discarded, PATTERN_D);
        if (btrfs_journal_begin() != 0 ||
            btrfs_journal_add(SCRATCH_BLOCK_1, discarded, SCRATCH_BYTES) != 0) {
            trans_result("abort", 0);
        } else {
            btrfs_journal_abort();
            trans_result("abort", read_scratch(device, SCRATCH_BLOCK_1, PATTERN_C) &&
                                  read_scratch(device, SCRATCH_BLOCK_2, PATTERN_C));
        }

        if (trans_failures == 0) {
            serial_puts("[btrfs-trans-test] PASS\n");
        } else {
            serial_printf("[btrfs-trans-test] FAIL (%d failure(s))\n",
                          trans_failures);
        }
        return;
    }

    if (state == BTRFS_JOURNAL_STATE_NONE) {
        /* First boot: the fixture must be untouched before the commit point. */
        trans_result("initial state", read_scratch(device, SCRATCH_BLOCK_1, PATTERN_A) &&
                                      read_scratch(device, SCRATCH_BLOCK_2, PATTERN_A));

        if (commit_scratch(PATTERN_B, 0) != 0) {
            trans_result("commit point", 0);
            serial_puts("[btrfs-trans-test] FAIL\n");
            return;
        }
        trans_result("commit point", read_scratch(device, SCRATCH_BLOCK_1, PATTERN_A) &&
                                     read_scratch(device, SCRATCH_BLOCK_2, PATTERN_A));
        serial_printf("[btrfs-trans-test] journal committed, entries not applied "
                      "(scratch still A)\n");
        serial_puts("[btrfs-trans-test] CRASH_AFTER_COMMIT\n");

        /* Wait for the harness to kill QEMU before the apply phase. */
        for (;;) {
            __asm__ __volatile__("hlt");
        }
    }

    serial_printf("[btrfs-trans-test] unexpected journal state %d\n", state);
    serial_puts("[btrfs-trans-test] FAIL\n");
}

#endif /* BTRFS_TRANS_TEST */
