#ifndef _TASK_CONCURRENCYTEST_H
#define _TASK_CONCURRENCYTEST_H

/* F1 concurrency/error-path kernel self-test. Runs as a kernel task in the
 * CONCURRENCY_TEST profile: storage, block-cache, USB mass storage, IPv4
 * networking (UDP echo plus concurrent pings) and the USB HID keyboard path
 * are driven from separate tasks while the shell reads injected keys and the
 * progress watchdog stays armed. */
void concurrency_selftest_task(void);

#endif /* _TASK_CONCURRENCYTEST_H */
