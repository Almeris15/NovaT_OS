#ifndef _BTRFS_SELFTEST_H
#define _BTRFS_SELFTEST_H

/* S0 read-path gate. Runs only when the kernel is built with BTRFS_TEST=1 and
 * one or more Btrfs fixture images are attached as extra disks. */
void btrfs_selftest_run(void);

/* S1 journal gate. Runs only when the kernel is built with BTRFS_TRANS_TEST=1
 * and the disposable journal fixture is attached. */
void btrfs_trans_selftest_run(void);

/* S2 tree-mutation gate. Runs only when the kernel is built with
 * BTRFS_MUTATE_TEST=1 and the writable mutation fixture is attached. */
void btrfs_mutate_selftest_run(void);

/* S3 data-path gate. Runs only when the kernel is built with
 * BTRFS_DATA_TEST=1 and the writable data fixture is attached. */
void btrfs_data_selftest_run(void);

/* S4 durability gate. Runs only when the kernel is built with
 * STORAGE_CRASH_TEST=1; the host selects the scenario/phase through the
 * fixture control block. */
void btrfs_crash_selftest_run(void);

/* F3 benchmark task. Runs only when the kernel is built with
 * BTRFS_BENCH_TEST=1 against a disposable writable fixture. */
void btrfs_bench_task(void);

#endif
