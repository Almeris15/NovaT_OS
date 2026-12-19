#ifndef _TASK_SCHEDTEST_H
#define _TASK_SCHEDTEST_H

/* Boot-time scheduler self-test, compiled in only for SCHEDULER_TEST=1. */
void scheduler_selftest(void);

/* Post-scheduler contention/stress kernel task for the SCHEDULER_TEST profile. */
void scheduler_stress_task(void);

#endif /* _TASK_SCHEDTEST_H */
