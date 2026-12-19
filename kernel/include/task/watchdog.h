#ifndef _TASK_WATCHDOG_H
#define _TASK_WATCHDOG_H

#include <stdint.h>

/* Progress watchdog with a diagnostic dump.
 *
 * Workloads that expect to make progress call watchdog_kick(); the watchdog
 * task wakes periodically and, if the last kick is older than the stall
 * threshold while timer ticks are still advancing, prints a diagnostic dump
 * (tick counters, current task, task list). It then resets the deadline so a
 * persistent stall reports periodically instead of flooding the serial log.
 */
void watchdog_init(void);
void watchdog_kick(void);
void watchdog_task(void);
uint32_t watchdog_stall_count(void);
void watchdog_disarm(void);

/* Test helper: run the same diagnostic dump path immediately. */
void watchdog_force_stall_check(void);

#endif /* _TASK_WATCHDOG_H */
