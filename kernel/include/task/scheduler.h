#ifndef _TASK_SCHEDULER_H
#define _TASK_SCHEDULER_H

#include <stdint.h>

/* Scheduler public API */

typedef enum {
    SCHED_POLICY_RR = 0,      /* Round-robin */
    SCHED_POLICY_PRIORITY = 1, /* Priority-based */
} sched_policy_t;

/* Initialize scheduler */
void scheduler_init(void);

/* Start scheduling (never returns) */
void scheduler_start(void) __attribute__((noreturn));

/* Get current task ID */
uint32_t scheduler_current_pid(void);

/* Yield CPU voluntarily */
void scheduler_yield(void);

/* Set scheduling policy */
void scheduler_set_policy(sched_policy_t policy);

/* Get current scheduling policy */
sched_policy_t scheduler_get_policy(void);

/* Timer tick handler (called from IRQ) */
void scheduler_tick(void);

/* Wake up a sleeping task */
void scheduler_wake(uint32_t pid);

/* Put current task to sleep for ms milliseconds */
void scheduler_sleep_ms(uint32_t ms);

#endif