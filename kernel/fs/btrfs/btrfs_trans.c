/*
 * NovaT_OS Btrfs transaction layer (S1).
 *
 * Block-level redo journal. The on-disk layout and the crash semantics are
 * documented in kernel/include/fs/btrfs_journal.h. The journal lives in the
 * first-megabyte area that Btrfs reserves below the first chunk, so it works
 * on images produced by standard tooling without changing any chunk mapping.
 */

#include <fs/btrfs.h>
#include <fs/btrfs_journal.h>
#include <drivers/block.h>
#include <drivers/block_cache.h>
#include <drivers/serial.h>
#include <lib/string.h>
#include <crypto.h>
#include <stddef.h>

#define JOURNAL_MAGIC "NVTJRNL1"
#define ENTRY_MAGIC   "NVTJENT1"
#define JOURNAL_VERSION 1u
#define DEVICE_SECTOR 512u

/* Field offsets inside the 4096-byte header block. */
#define HEADER_CSUM_OFF 0x30
/* Field offset inside the 512-byte entry header. */
#define ENTRY_CSUM_OFF 0x18

typedef struct {
    uint8_t  magic[8];
    uint32_t version;
    uint32_t state;
    uint32_t entry_count;
    uint32_t reserved;
    uint64_t sequence;
    uint8_t  fsid[16];
    uint8_t  checksum[32];
} __attribute__((packed)) journal_header_t;

typedef struct {
    uint8_t  magic[8];
    uint64_t target;
    uint32_t length;
    uint32_t reserved;
    uint8_t  checksum[32];
} __attribute__((packed)) journal_entry_header_t;

_Static_assert(sizeof(journal_header_t) <= HEADER_CSUM_OFF + 32,
               "journal header fields overlap the checksum");

typedef struct {
    uint64_t target;
    uint32_t length;
    uint8_t  data[BTRFS_JOURNAL_MAX_ENTRY_BYTES];
} pending_entry_t;

static pending_entry_t pending[BTRFS_JOURNAL_MAX_ENTRIES];
static int pending_count;
static int journal_state = BTRFS_JOURNAL_STATE_NONE;
static uint64_t last_sequence;

/* Scratch blocks for journal I/O. Static because kernel task stacks are 8 KiB
 * and none of these buffers may live on the stack. */
static uint8_t header_block[BTRFS_JOURNAL_HEADER_SIZE];
static uint8_t header_check[BTRFS_JOURNAL_HEADER_SIZE];
static uint8_t entry_header_block[BTRFS_JOURNAL_ENTRY_HEADER];
static uint8_t entry_data[BTRFS_JOURNAL_MAX_ENTRY_BYTES];

static uint64_t journal_device_bytes(void) {
    if (!btrfs_fs.device) return 0;
    return block_get_size(btrfs_fs.device) * (uint64_t)DEVICE_SECTOR;
}

static int journal_read(uint64_t physical, uint32_t length, void* buffer) {
    if (!btrfs_fs.device || (physical % DEVICE_SECTOR) != 0 ||
        (length % DEVICE_SECTOR) != 0 || length == 0) {
        return -1;
    }
    uint32_t lba = (uint32_t)(physical / DEVICE_SECTOR);
    uint16_t count = (uint16_t)(length / DEVICE_SECTOR);
    int rc = block_read(btrfs_fs.device, lba, count, buffer);
    return rc == (int)count ? 0 : -1;
}

static int journal_write(uint64_t physical, uint32_t length, const void* buffer) {
    if (!btrfs_fs.device || (physical % DEVICE_SECTOR) != 0 ||
        (length % DEVICE_SECTOR) != 0 || length == 0) {
        return -1;
    }
    uint32_t lba = (uint32_t)(physical / DEVICE_SECTOR);
    uint16_t count = (uint16_t)(length / DEVICE_SECTOR);
    int rc = block_write(btrfs_fs.device, lba, count, buffer);
    return rc == (int)count ? 0 : -1;
}

static int in_journal_area(uint64_t physical, uint32_t length) {
    uint64_t end = physical + length;
    return physical < BTRFS_JOURNAL_END && end > BTRFS_JOURNAL_OFFSET;
}

static void block_checksum(uint8_t* block, uint32_t size, uint32_t offset,
                           uint8_t out[32]) {
    memset(block + offset, 0, 32);
    blake2b(out, 32, block, size);
}

/* Returns 1 when the header slot is valid, 0 when it holds no journal, and
 * -1/-2 when it carries our magic but is corrupt or belongs to another fs. */
static int header_candidate(uint64_t physical, journal_header_t* out) {
    if (journal_read(physical, BTRFS_JOURNAL_HEADER_SIZE, header_check) != 0) {
        return -1;
    }
    const journal_header_t* h = (const journal_header_t*)header_check;
    if (memcmp(h->magic, JOURNAL_MAGIC, 8) != 0) return 0;
    if (h->version != JOURNAL_VERSION) return -1;
    if (h->state != BTRFS_JOURNAL_STATE_COMMITTED &&
        h->state != BTRFS_JOURNAL_STATE_APPLIED) {
        return -1;
    }
    if (h->entry_count > BTRFS_JOURNAL_MAX_ENTRIES) return -1;

    uint8_t stored[32];
    memcpy(stored, h->checksum, 32);
    uint8_t sum[32];
    block_checksum(header_check, BTRFS_JOURNAL_HEADER_SIZE, HEADER_CSUM_OFF, sum);
    if (memcmp(sum, stored, 32) != 0) return -1;

    if (memcmp(h->fsid, btrfs_fs.sb.fsid, BTRFS_FSID_SIZE) != 0) return -2;

    if (out) memcpy(out, h, sizeof(*out));
    return 1;
}

static int journal_write_header(uint32_t state, uint32_t count, uint64_t sequence) {
    memset(header_block, 0, sizeof(header_block));
    journal_header_t* h = (journal_header_t*)header_block;
    memcpy(h->magic, JOURNAL_MAGIC, 8);
    h->version = JOURNAL_VERSION;
    h->state = state;
    h->entry_count = count;
    h->sequence = sequence;
    memcpy(h->fsid, btrfs_fs.sb.fsid, BTRFS_FSID_SIZE);
    uint8_t sum[32];
    block_checksum(header_block, BTRFS_JOURNAL_HEADER_SIZE, HEADER_CSUM_OFF, sum);
    memcpy(h->checksum, sum, 32);

    uint64_t slot = (sequence & 1u) ? BTRFS_JOURNAL_HEADER_A
                                    : BTRFS_JOURNAL_HEADER_B;
    if (journal_write(slot, BTRFS_JOURNAL_HEADER_SIZE, header_block) != 0) {
        serial_puts("[btrfs] journal: header write failed\n");
        return -1;
    }
    if (block_sync(btrfs_fs.device) != 0) {
        serial_puts("[btrfs] journal: header sync failed\n");
        return -1;
    }
    return 0;
}

static int journal_write_entry(int index) {
    pending_entry_t* entry = &pending[index];
    uint64_t slot = BTRFS_JOURNAL_ENTRIES +
                    (uint64_t)index * BTRFS_JOURNAL_ENTRY_SLOT;

    memset(entry_header_block, 0, sizeof(entry_header_block));
    journal_entry_header_t* h = (journal_entry_header_t*)entry_header_block;
    memcpy(h->magic, ENTRY_MAGIC, 8);
    h->target = entry->target;
    h->length = entry->length;
    blake2b_state_t hash;
    blake2b_init(&hash, 32);
    blake2b_update(&hash, entry_header_block, ENTRY_CSUM_OFF);
    blake2b_update(&hash, entry->data, entry->length);
    blake2b_final(&hash, h->checksum, 32);

    if (journal_write(slot, BTRFS_JOURNAL_ENTRY_HEADER, entry_header_block) != 0) {
        return -1;
    }
    return journal_write(slot + BTRFS_JOURNAL_ENTRY_HEADER, entry->length,
                         entry->data);
}

static int journal_verify_entry(int index, uint64_t* target, uint32_t* length) {
    uint64_t slot = BTRFS_JOURNAL_ENTRIES +
                    (uint64_t)index * BTRFS_JOURNAL_ENTRY_SLOT;
    if (journal_read(slot, BTRFS_JOURNAL_ENTRY_HEADER, entry_header_block) != 0) {
        return -1;
    }
    const journal_entry_header_t* h =
        (const journal_entry_header_t*)entry_header_block;
    if (memcmp(h->magic, ENTRY_MAGIC, 8) != 0) return -1;
    if (h->length < DEVICE_SECTOR ||
        h->length > BTRFS_JOURNAL_MAX_ENTRY_BYTES ||
        (h->length % DEVICE_SECTOR) != 0) {
        return -1;
    }
    if ((h->target % DEVICE_SECTOR) != 0) return -1;
    if (h->target + h->length > journal_device_bytes()) return -1;
    if (in_journal_area(h->target, h->length)) return -1;

    if (journal_read(slot + BTRFS_JOURNAL_ENTRY_HEADER, h->length,
                     entry_data) != 0) {
        return -1;
    }
    uint8_t sum[32];
    blake2b_state_t hash;
    blake2b_init(&hash, 32);
    blake2b_update(&hash, entry_header_block, ENTRY_CSUM_OFF);
    blake2b_update(&hash, entry_data, h->length);
    blake2b_final(&hash, sum, 32);
    if (memcmp(sum, h->checksum, 32) != 0) return -1;

    *target = h->target;
    *length = h->length;
    return 0;
}

static int journal_apply_entries(uint32_t count) {
    for (uint32_t i = 0; i < count; i++) {
        uint64_t target = 0;
        uint32_t length = 0;
        if (journal_verify_entry((int)i, &target, &length) != 0) {
            serial_printf("[btrfs] journal: entry %u failed verification\n", i);
            return -1;
        }
        if (journal_write(target, length, entry_data) != 0) {
            serial_printf("[btrfs] journal: apply to 0x%llx failed\n",
                          (unsigned long long)target);
            return -1;
        }
    }
    if (block_sync(btrfs_fs.device) != 0) {
        serial_puts("[btrfs] journal: apply sync failed\n");
        return -1;
    }
    block_cache_invalidate(btrfs_fs.device);
    return 0;
}

static int journal_pick_header(journal_header_t* out) {
    journal_header_t a;
    journal_header_t b;
    int ar = header_candidate(BTRFS_JOURNAL_HEADER_A, &a);
    int br = header_candidate(BTRFS_JOURNAL_HEADER_B, &b);

    if (ar == -2 || br == -2) {
        serial_puts("[btrfs] journal: ignoring a journal from another "
                    "filesystem\n");
        if (ar == -2) ar = 0;
        if (br == -2) br = 0;
    }

    if (ar == 1 && br == 1) {
        *out = (b.sequence > a.sequence) ? b : a;
        return 1;
    }
    if (ar == 1) {
        if (br == -1) {
            serial_puts("[btrfs] journal: newest header is torn, using the "
                        "previous commit\n");
        }
        *out = a;
        return 1;
    }
    if (br == 1) {
        if (ar == -1) {
            serial_puts("[btrfs] journal: newest header is torn, using the "
                        "previous commit\n");
        }
        *out = b;
        return 1;
    }
    if (ar == 0 && br == 0) return 0;

    /* A header that carries our magic but fails its checksum was never
     * successfully committed (the commit point is the synced header write),
     * so the transaction it describes must be discarded. */
    serial_puts("[btrfs] journal: discarding incomplete transaction header\n");
    return 0;
}

int btrfs_journal_replay(void) {
    journal_state = BTRFS_JOURNAL_STATE_NONE;

    if (!btrfs_fs.device) return -1;

    journal_header_t header;
    int found = journal_pick_header(&header);
    if (found < 0) return -1;
    if (found == 0) {
        last_sequence = 0;
        return 0;
    }

    last_sequence = header.sequence;

    if (header.state == BTRFS_JOURNAL_STATE_COMMITTED) {
        serial_printf("[btrfs] journal: replaying committed transaction "
                      "sequence=%llu entries=%u\n",
                      (unsigned long long)header.sequence, header.entry_count);
        if (journal_apply_entries(header.entry_count) != 0) {
            serial_puts("[btrfs] journal: replay failed\n");
            return -1;
        }
        if (journal_write_header(BTRFS_JOURNAL_STATE_APPLIED,
                                 header.entry_count,
                                 header.sequence + 1) != 0) {
            return -1;
        }
        last_sequence = header.sequence + 1;
        journal_state = BTRFS_JOURNAL_STATE_APPLIED;
        serial_printf("[btrfs] journal replay: applied %u entries "
                      "(sequence %llu)\n",
                      header.entry_count, (unsigned long long)last_sequence);
    } else {
        journal_state = BTRFS_JOURNAL_STATE_APPLIED;
    }
    return 0;
}

int btrfs_journal_begin(void) {
    pending_count = 0;
    return 0;
}

int btrfs_journal_add(uint64_t physical, const void* data, uint32_t length) {
    if (!data) return -1;
    if (pending_count >= BTRFS_JOURNAL_MAX_ENTRIES) {
        serial_puts("[btrfs] journal: transaction is full\n");
        return -1;
    }
    if (length < DEVICE_SECTOR || length > BTRFS_JOURNAL_MAX_ENTRY_BYTES ||
        (length % DEVICE_SECTOR) != 0) {
        serial_puts("[btrfs] journal: invalid entry length\n");
        return -1;
    }
    if ((physical % DEVICE_SECTOR) != 0 ||
        physical + length > journal_device_bytes() ||
        in_journal_area(physical, length)) {
        serial_puts("[btrfs] journal: invalid entry target\n");
        return -1;
    }

    pending_entry_t* entry = &pending[pending_count++];
    entry->target = physical;
    entry->length = length;
    memcpy(entry->data, data, length);
    return 0;
}

static int journal_commit_internal(int apply) {
    if (pending_count == 0) return 0;

    uint64_t sequence = last_sequence + 1;

    for (int i = 0; i < pending_count; i++) {
        if (journal_write_entry(i) != 0) {
            serial_printf("[btrfs] journal: entry %d write failed\n", i);
            return -1;
        }
    }

    /* The COMMITTED header is the commit point. Everything before it is
     * invisible to replay if the machine dies here. */
    if (journal_write_header(BTRFS_JOURNAL_STATE_COMMITTED,
                             (uint32_t)pending_count, sequence) != 0) {
        return -1;
    }
    last_sequence = sequence;
    journal_state = BTRFS_JOURNAL_STATE_COMMITTED;
    serial_printf("[btrfs] journal: committed sequence=%llu entries=%d\n",
                  (unsigned long long)sequence, pending_count);

    if (!apply) {
        /* Crash-injection harness: leave the committed transaction on disk. */
        return 0;
    }

    if (journal_apply_entries((uint32_t)pending_count) != 0) {
        return -1;
    }
    if (journal_write_header(BTRFS_JOURNAL_STATE_APPLIED,
                             (uint32_t)pending_count, sequence + 1) != 0) {
        return -1;
    }
    last_sequence = sequence + 1;
    journal_state = BTRFS_JOURNAL_STATE_APPLIED;
    pending_count = 0;
    serial_printf("[btrfs] journal: applied sequence=%llu\n",
                  (unsigned long long)last_sequence);
    return 0;
}

int btrfs_journal_commit(void) {
    return journal_commit_internal(1);
}

void btrfs_journal_abort(void) {
    pending_count = 0;
}

int btrfs_journal_state(void) {
    return journal_state;
}

uint64_t btrfs_journal_sequence(void) {
    return last_sequence;
}

#if (defined(BTRFS_TRANS_TEST) && BTRFS_TRANS_TEST) || \
    (defined(BTRFS_DATA_TEST) && BTRFS_DATA_TEST) || \
    (defined(STORAGE_CRASH_TEST) && STORAGE_CRASH_TEST)
int btrfs_journal_commit_test(int apply) {
    return journal_commit_internal(apply ? 1 : 0);
}
#endif

#if defined(STORAGE_CRASH_TEST) && STORAGE_CRASH_TEST
static void __attribute__((noreturn)) journal_crash_halt(void) {
    /* Model an interrupted power supply: the CPU stops before any later write
     * can reach the device. The test harness kills QEMU once it sees the
     * marker, so the on-disk image reflects exactly the injected point. */
    for (;;) {
        __asm__ __volatile__("cli; hlt");
    }
}

int btrfs_journal_crash_commit(int point) {
    if (pending_count == 0) return 0;
    if (point != BTRFS_JOURNAL_CRASH_BEFORE_COMMIT &&
        point != BTRFS_JOURNAL_CRASH_AFTER_COMMIT) {
        return -1;
    }

    uint64_t sequence = last_sequence + 1;
    for (int i = 0; i < pending_count; i++) {
        if (journal_write_entry(i) != 0) {
            serial_printf("[btrfs] journal: entry %d write failed\n", i);
            return -1;
        }
    }
    /* Entries are durable before the decision point, so the only difference
     * between the two cases is the COMMITTED header. */
    if (block_sync(btrfs_fs.device) != 0) {
        serial_puts("[btrfs] journal: crash-point sync failed\n");
        return -1;
    }

    if (point == BTRFS_JOURNAL_CRASH_BEFORE_COMMIT) {
        serial_printf("[btrfs-storage-crash-test] CRASH_BEFORE_COMMIT "
                      "entries=%d\n", pending_count);
        journal_crash_halt();
    }

    if (journal_write_header(BTRFS_JOURNAL_STATE_COMMITTED,
                             (uint32_t)pending_count, sequence) != 0) {
        return -1;
    }
    last_sequence = sequence;
    journal_state = BTRFS_JOURNAL_STATE_COMMITTED;
    serial_printf("[btrfs] journal: committed sequence=%llu entries=%d\n",
                  (unsigned long long)sequence, pending_count);
    serial_printf("[btrfs-storage-crash-test] CRASH_AFTER_COMMIT entries=%d\n",
                  pending_count);
    journal_crash_halt();
}
#endif
