#ifndef DRIVERS_TIMETEST_H
#define DRIVERS_TIMETEST_H

/* P5/G13 boot self-test. Runs as a kernel task after the scheduler starts so
 * timer sleeps observe real interrupt delivery. */
void vm_time_selftest_task(void);

#endif
