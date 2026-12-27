#ifndef _BTRFS_JOURNAL_H
#define _BTRFS_JOURNAL_H

#include <stdint.h>

/* NovaT redo journal for on-disk Btrfs transactions (S1).
 *
 * Btrfs itself keeps its transaction log in a log tree. Writing a real log
 * tree is part of the later tree-mutation work, so S1 uses a dedicated
 * block-level redo journal in the 1 MiB area that Btrfs reserves below the
 * first chunk (0x20000..0x100000). The journal is optional: an image whose
 * journal area is empty (including a filesystem created by mkfs.btrfs) is
 * mounted normally.
 *
 * Protocol:
 *   1. begin() collects block images in memory.
 *   2. commit() writes the entry payloads, then a COMMITTED header, and syncs.
 *      The header write is the commit point.
 *   3. The entries are applied to their target blocks and the header becomes
 *      APPLIED. Replay is idempotent, so a crash during the apply phase simply
 *      re-applies the whole transaction on the next mount.
 *
 * A crash before the COMMITTED header is durable leaves the previous header in
 * place, so the transaction is not replayed and the old state survives. Two
 * alternating header slots protect the commit point from a torn header write.
 *
 * Entry slots are reused, so commit() must not be called while an earlier
 * transaction is COMMITTED but not yet applied; commit() applies its entries
 * and writes APPLIED before returning, and mount replays first.
 */

#define BTRFS_JOURNAL_OFFSET        0x20000ULL
#define BTRFS_JOURNAL_END           0x100000ULL
#define BTRFS_JOURNAL_HEADER_A      0x20000ULL
#define BTRFS_JOURNAL_HEADER_B      0x21000ULL
#define BTRFS_JOURNAL_ENTRIES       0x22000ULL
#define BTRFS_JOURNAL_HEADER_SIZE   4096
#define BTRFS_JOURNAL_ENTRY_HEADER  512
/* A path-copy metadata update can journal every new block along its CoW paths
 * plus the root and extent tree blocks in one commit, and S3 range writes
 * journal the data blocks of one write chunk together with the updated
 * filesystem and checksum trees. The entries area below the first chunk holds
 * 197 slots, so 128 is a safe bound that still leaves the reserved journal
 * layout unchanged. */
#define BTRFS_JOURNAL_MAX_ENTRIES   128
#define BTRFS_JOURNAL_MAX_ENTRY_BYTES 4096
#define BTRFS_JOURNAL_ENTRY_SLOT    (BTRFS_JOURNAL_ENTRY_HEADER + BTRFS_JOURNAL_MAX_ENTRY_BYTES)

/* Values stored in the on-disk header. */
#define BTRFS_JOURNAL_STATE_NONE     0
#define BTRFS_JOURNAL_STATE_COMMITTED 1
#define BTRFS_JOURNAL_STATE_APPLIED  2

/* Replay a committed journal. Called from btrfs_mount() after the superblock is
 * validated but before the chunk map or any tree block is read. Returns 0 when
 * there is nothing to replay or the replay succeeded, -1 when a committed
 * journal cannot be replayed safely. */
int btrfs_journal_replay(void);

/* Start a new in-memory transaction. Discards any uncommitted entries. */
int btrfs_journal_begin(void);

/* Add one block image to the pending transaction. `physical` is a physical
 * byte offset, `length` is a multiple of 512 between 512 and 4096. */
int btrfs_journal_add(uint64_t physical, const void* data, uint32_t length);

/* Commit the pending transaction and apply it. Returns 0 on success. */
int btrfs_journal_commit(void);

/* Discard pending, uncommitted entries. A transaction that already reached
 * its COMMITTED header is durable and is not discarded. */
void btrfs_journal_abort(void);

/* Last journal state observed by replay/commit. */
int btrfs_journal_state(void);

/* Sequence number of the last durable header (test/diagnostic use). */
uint64_t btrfs_journal_sequence(void);

#if (defined(BTRFS_TRANS_TEST) && BTRFS_TRANS_TEST) || \
    (defined(BTRFS_DATA_TEST) && BTRFS_DATA_TEST) || \
    (defined(STORAGE_CRASH_TEST) && STORAGE_CRASH_TEST)
/* Test hook: `apply == 0` stops after the COMMITTED header is durable, which
 * lets the crash harness kill QEMU exactly at the commit point. */
int btrfs_journal_commit_test(int apply);
#endif

#if defined(STORAGE_CRASH_TEST) && STORAGE_CRASH_TEST
/* S4 power-loss injection. Both points write and sync the entry payloads, then
 * halt the CPU so the host can kill QEMU:
 *   BEFORE (2): no COMMITTED header, so replay must ignore the transaction and
 *               the previous committed state must survive.
 *   AFTER (3):  COMMITTED header is durable, so the next mount must replay it.
 * The values are outside the commit mode used by btrfs_mutate_commit(), where
 * 1 applies normally and 0 stops after the commit point without applying.
 * The functions never return. */
#define BTRFS_JOURNAL_CRASH_BEFORE_COMMIT 2
#define BTRFS_JOURNAL_CRASH_AFTER_COMMIT  3
int btrfs_journal_crash_commit(int point);
#endif

#endif
