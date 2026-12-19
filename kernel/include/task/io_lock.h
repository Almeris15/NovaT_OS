#ifndef _TASK_IO_LOCK_H
#define _TASK_IO_LOCK_H

/*
 * Shared recursive mutexes for polled driver stacks.
 *
 * Storage (block/cache/ATA/AHCI) and USB (xHCI/USB-MSC) share one lock so a
 * transfer cannot interleave with descriptor-ring or DMA-buffer updates in
 * another task. Networking (e1000 + net.c) has a separate lock and must never
 * be held across a blocking sleep (net_arp_resolve/net_ping release it around
 * timer_sleep_ms). Both locks are recursive because public entry points call
 * lower layers that take the same lock.
 */
void io_lock_init(void);
void io_lock(void);
void io_unlock(void);

void net_lock_init(void);
void net_lock(void);
void net_unlock(void);

#endif /* _TASK_IO_LOCK_H */
