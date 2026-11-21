/* Scheduler selection and sleep/deadline self-test.
 *
 * Runs before the first task starts, against freshly created task control
 * blocks. It never enters a task, so it can assert the picker and wake logic
 * deterministically without depending on interrupt timing.
 */
#include <task/schedtest.h>

#if SCHEDULER_TEST
#include <stdint.h>
#include <stddef.h>
#include <drivers/serial.h>
#include <task/task.h>

static int schedtest_failures = 0;
static const char* schedtest_current = "";

static void schedtest_check(int ok) {
    serial_printf("[schedtest] %s %s\n", schedtest_current,
                  ok ? "PASSED" : "FAILED");
    if (!ok) schedtest_failures++;
}

void scheduler_selftest(void) {
    serial_puts("[schedtest] scheduler self-test start\n");

    task_t* a = task_create("sched-a");
    task_t* b = task_create("sched-b");
    task_t* c = task_create("sched-c");
    if (!a || !b || !c) {
        schedtest_current = "task allocation";
        schedtest_check(0);
        return;
    }

    a->priority = 100;
    b->priority = 100;
    c->priority = 100;

    schedtest_current = "round-robin head";
    schedtest_check(task_pick_next(NULL) == a);

    schedtest_current = "round-robin a->b";
    schedtest_check(task_pick_next(a) == b);

    schedtest_current = "round-robin b->c";
    schedtest_check(task_pick_next(b) == c);

    schedtest_current = "round-robin wrap c->a";
    schedtest_check(task_pick_next(c) == a);

    b->priority = 110;
    schedtest_current = "priority beats round-robin";
    schedtest_check(task_pick_next(a) == b);
    b->priority = 100;

    c->state = TASK_BLOCKED;
    c->wake_tick = 500;
    task_wake_expired(499);
    schedtest_current = "sleep holds before deadline";
    schedtest_check(c->state == TASK_BLOCKED);

    task_wake_expired(500);
    schedtest_current = "sleep wakes at deadline";
    schedtest_check(c->state == TASK_READY && c->wake_tick == 0);

    b->state = TASK_BLOCKED;
    schedtest_current = "blocked task skipped";
    schedtest_check(task_pick_next(a) == c);
    b->state = TASK_READY;

    task_delete(a->pid);
    task_delete(b->pid);
    task_delete(c->pid);

    serial_printf("[schedtest] scheduler self-test %s\n",
                  schedtest_failures == 0 ? "PASSED" : "FAILED");
}

#else

void scheduler_selftest(void) {
}

#endif /* SCHEDULER_TEST */
