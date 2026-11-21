#ifndef _TASK_SCHEDULER_H
#define _TASK_SCHEDULER_H

#include <stdint.h>
#include <task/task.h>

/* Scheduler public API.
 *
 * Ticks are driven by the timer IRQ at SCHEDULER_HZ (100 Hz). Blocking calls
 * set a deadline in ticks and the tick handler wakes them when it expires. */

#define SCHEDULER_HZ 100

typedef enum {
    SCHED_POLICY_RR = 0,       /* Round-robin among the highest ready priority */
    SCHED_POLICY_PRIORITY = 1, /* Strict priority (current implementation) */
} sched_policy_t;

/* Enter the first task; does not return. */
void scheduler_start(task_t* first_task);

/* Timer/IRQ hook: save the frame, wake sleepers, and return the frame to
 * resume (possibly another task's). */
uint64_t scheduler_tick(irq_frame_t* frame);

/* Choose the highest-priority READY task, round-robin from `current`. */
task_t* task_pick_next(task_t* current);

/* Wake tasks whose wake_tick deadline is at or before `now`. */
void task_wake_expired(uint64_t now);

/* Wake a blocked task by PID (clears its sleep deadline). */
void scheduler_wake(uint32_t pid);

#endif /* _TASK_SCHEDULER_H */
