#ifndef _BTRFS_SELFTEST_H
#define _BTRFS_SELFTEST_H

/* S0 read-path gate. Runs only when the kernel is built with BTRFS_TEST=1 and
 * one or more Btrfs fixture images are attached as extra disks. */
void btrfs_selftest_run(void);

/* S1 journal gate. Runs only when the kernel is built with BTRFS_TRANS_TEST=1
 * and the disposable journal fixture is attached. */
void btrfs_trans_selftest_run(void);

#endif
