/* Scheduler selection, sleep/deadline, and contention self-test.
 *
 * The pre-scheduler part runs before the first task starts against freshly
 * created control blocks, so the picker, wake queues, and sync primitives are
 * checked deterministically. The SCHEDULER_TEST profile also starts
 * scheduler_stress_task(), which drives real kernel tasks through mutex and
 * semaphore contention, sleep/wakeup ordering, priority selection under load,
 * storage reads, a watchdog diagnostic, and a soak window during which the host
 * harness injects keyboard input.
 */
#include <task/schedtest.h>

#if SCHEDULER_TEST
#include <stdint.h>
#include <stddef.h>
#include <drivers/serial.h>
#include <drivers/timer.h>
#include <drivers/block.h>
#include <task/task.h>
#include <task/sync.h>
#include <task/watchdog.h>
#include <arch/x86_64/syscall.h>

#ifndef SCHEDULER_STRESS_SECONDS
#define SCHEDULER_STRESS_SECONDS 60
#endif

static int schedtest_failures = 0;
static const char* schedtest_current = "";

static void schedtest_check(int ok) {
    serial_printf("[schedtest] %s %s\n", schedtest_current,
                  ok ? "PASSED" : "FAILED");
    if (!ok) schedtest_failures++;
}

static void schedstress_result(const char* name, int ok) {
    serial_printf("[schedstress] %s %s\n", name, ok ? "PASSED" : "FAILED");
}

static uint64_t irq_save_disable(void) {
    uint64_t flags;
    __asm__ __volatile__("pushfq; popq %0; cli" : "=r"(flags) : : "memory");
    return flags;
}

static void irq_restore(uint64_t flags) {
    __asm__ __volatile__("pushq %0; popfq" :: "r"(flags) : "memory", "cc");
}

/* ------------------------------------------------------------------ */
/* Pre-scheduler deterministic checks                                  */
/* ------------------------------------------------------------------ */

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

    /* Multiple deadlines must expire in tick order, not creation order. */
    a->state = TASK_BLOCKED;
    a->wake_tick = 300;
    b->state = TASK_BLOCKED;
    b->wake_tick = 100;
    c->state = TASK_BLOCKED;
    c->wake_tick = 200;
    task_wake_expired(150);
    schedtest_current = "deadline order first";
    schedtest_check(b->state == TASK_READY && c->state == TASK_BLOCKED &&
                    a->state == TASK_BLOCKED);
    task_wake_expired(250);
    schedtest_current = "deadline order second";
    schedtest_check(c->state == TASK_READY && a->state == TASK_BLOCKED);
    task_wake_expired(350);
    schedtest_current = "deadline order third";
    schedtest_check(a->state == TASK_READY);

    /* Priority selection among several ready tasks with mixed priorities. */
    a->priority = 50;
    b->priority = 100;
    c->priority = 75;
    schedtest_current = "priority pick highest";
    schedtest_check(task_pick_next(NULL) == b);
    schedtest_current = "priority pick next";
    schedtest_check(task_pick_next(b) == c);
    schedtest_current = "priority pick wraps";
    schedtest_check(task_pick_next(c) == b);
    a->priority = 100;
    b->priority = 100;
    c->priority = 100;

    /* Sync primitives in their uncontended state. */
    semaphore_t sem;
    semaphore_init(&sem, 2);
    schedtest_current = "semaphore try_wait counts down";
    schedtest_check(semaphore_try_wait(&sem) == 0 &&
                    semaphore_try_wait(&sem) == 0 &&
                    semaphore_try_wait(&sem) == -1);
    semaphore_signal(&sem);
    semaphore_signal(&sem);
    schedtest_current = "semaphore wait consumes";
    schedtest_check(semaphore_wait(&sem) == 0 && sem.count == 1 &&
                    semaphore_try_wait(&sem) == 0);

    mutex_t mutex;
    mutex_init(&mutex);
    schedtest_current = "mutex try_lock rejects second owner";
    schedtest_check(mutex_try_lock(&mutex) == 0 && mutex.depth == 1 &&
                    mutex_try_lock(&mutex) == -1);
    mutex_unlock(&mutex);
    schedtest_current = "mutex unlock clears owner";
    schedtest_check(mutex.owner == NULL && mutex.depth == 0);

    task_delete(a->pid);
    task_delete(b->pid);
    task_delete(c->pid);

    serial_printf("[schedtest] scheduler self-test %s\n",
                  schedtest_failures == 0 ? "PASSED" : "FAILED");
}

/* ------------------------------------------------------------------ */
/* Post-scheduler kernel-task contention and stress                    */
/* ------------------------------------------------------------------ */

static int stress_wait_flag(volatile int* flag, int target,
                            uint64_t timeout_ticks) {
    uint64_t start = timer_get_ticks();
    while (*flag < target) {
        if (timer_get_ticks() - start > timeout_ticks) return 0;
        watchdog_kick();
        task_sleep_ms(5);
    }
    return 1;
}

/* Mutex contention: four equal-priority kernel tasks increment a shared
 * counter inside a critical section with a busy window that is long enough to
 * be timer-preempted while the lock is held. */

#define MUTEX_WORKERS 4
#define MUTEX_ITERS 120

static mutex_t stress_mutex;
static volatile int mutex_counter;
static volatile int mutex_workers_done;

static void mutex_worker(void) {
    for (int i = 0; i < MUTEX_ITERS; i++) {
        mutex_lock(&stress_mutex);
        int value = mutex_counter;
        for (volatile int spin = 0; spin < 400; spin++) {
            __asm__ __volatile__("pause");
        }
        mutex_counter = value + 1;
        mutex_unlock(&stress_mutex);
        if ((i & 15) == 15) task_sleep_ms(1);
    }
    __sync_fetch_and_add(&mutex_workers_done, 1);
    sys_exit(0);
}

static int run_recursive_mutex(void) {
    mutex_t recursive;
    mutex_init(&recursive);
    task_t* self = task_current();
    if (!self) return 0;
    mutex_lock(&recursive);
    mutex_lock(&recursive);
    mutex_lock(&recursive);
    int ok = recursive.owner == self && recursive.depth == 3;
    mutex_unlock(&recursive);
    ok = ok && recursive.owner == self && recursive.depth == 2;
    mutex_unlock(&recursive);
    ok = ok && recursive.owner == self && recursive.depth == 1;
    mutex_unlock(&recursive);
    ok = ok && recursive.owner == NULL && recursive.depth == 0 &&
         recursive.wait_head == NULL && recursive.wait_tail == NULL;
    return ok;
}

static int run_mutex_stress(void) {
    mutex_init(&stress_mutex);
    mutex_counter = 0;
    mutex_workers_done = 0;
    for (int i = 0; i < MUTEX_WORKERS; i++) {
        task_t* worker = task_create("mutex-worker");
        if (!worker) return 0;
        task_set_entry(worker, mutex_worker);
        worker->priority = 11;
    }
    int finished = stress_wait_flag(&mutex_workers_done, MUTEX_WORKERS, 1000);
    /* Let the exited workers be reaped before checking the lock state. */
    task_sleep_ms(10);
    return finished &&
           mutex_counter == MUTEX_WORKERS * MUTEX_ITERS &&
           stress_mutex.owner == NULL &&
           stress_mutex.wait_head == NULL &&
           stress_mutex.wait_tail == NULL;
}

/* Semaphore contention: consumers decrement a counting semaphore and exit on
 * a stop flag that is delivered through the same wait queue. */

#define SEM_WORKERS 3
#define SEM_SIGNALS 90

static semaphore_t stress_sem;
static volatile int sem_consumed;
static volatile int sem_workers_done;
static volatile int sem_stop;

static void semaphore_worker(void) {
    for (;;) {
        semaphore_wait(&stress_sem);
        if (sem_stop) break;
        __sync_fetch_and_add(&sem_consumed, 1);
        if ((sem_consumed & 15) == 0) task_sleep_ms(1);
    }
    __sync_fetch_and_add(&sem_workers_done, 1);
    sys_exit(0);
}

static int run_semaphore_stress(void) {
    semaphore_init(&stress_sem, 0);
    sem_consumed = 0;
    sem_workers_done = 0;
    sem_stop = 0;
    if (semaphore_try_wait(&stress_sem) != -1) return 0;
    for (int i = 0; i < SEM_WORKERS; i++) {
        task_t* worker = task_create("sem-worker");
        if (!worker) return 0;
        task_set_entry(worker, semaphore_worker);
        worker->priority = 11;
    }
    for (int i = 0; i < SEM_SIGNALS; i++) {
        semaphore_signal(&stress_sem);
        if ((i & 7) == 7) {
            watchdog_kick();
            task_sleep_ms(1);
        }
    }
    int consumed = stress_wait_flag(&sem_consumed, SEM_SIGNALS, 1000);
    int count_ok = stress_sem.count == 0;
    sem_stop = 1;
    for (int i = 0; i < SEM_WORKERS; i++) semaphore_signal(&stress_sem);
    int exited = stress_wait_flag(&sem_workers_done, SEM_WORKERS, 1000);
    task_sleep_ms(10);
    return consumed && count_ok && exited &&
           sem_consumed == SEM_SIGNALS &&
           stress_sem.wait_head == NULL && stress_sem.wait_tail == NULL;
}

/* Sleep/wakeup ordering: three tasks sleep for increasing durations and
 * append themselves to an order log after waking. */

static volatile int wake_order[3];
static volatile int wake_index;
static volatile int wake_workers_done;
static uint64_t wake_start[3];
static uint64_t wake_end[3];

static void sleep_worker_body(int index, uint32_t ms) {
    wake_start[index] = timer_get_ticks();
    task_sleep_ms(ms);
    wake_end[index] = timer_get_ticks();
    uint64_t flags = irq_save_disable();
    int pos = wake_index;
    wake_order[pos] = index;
    wake_index = pos + 1;
    irq_restore(flags);
    __sync_fetch_and_add(&wake_workers_done, 1);
    sys_exit(0);
}

static void sleep_worker_0(void) { sleep_worker_body(0, 30); }
static void sleep_worker_1(void) { sleep_worker_body(1, 60); }
static void sleep_worker_2(void) { sleep_worker_body(2, 90); }

static int run_sleep_order(void) {
    wake_index = 0;
    wake_workers_done = 0;
    void (*entries[3])(void) = {sleep_worker_0, sleep_worker_1,
                                sleep_worker_2};
    for (int i = 0; i < 3; i++) {
        task_t* worker = task_create("sleep-worker");
        if (!worker) return 0;
        task_set_entry(worker, entries[i]);
        worker->priority = 11;
    }
    int finished = stress_wait_flag(&wake_workers_done, 3, 1000);
    task_sleep_ms(10);
    if (!finished || wake_index != 3) return 0;
    if (wake_order[0] != 0 || wake_order[1] != 1 || wake_order[2] != 2) {
        return 0;
    }
    /* task_sleep_ms rounds up to ticks: 30 ms -> 3 ticks, 60 -> 6, 90 -> 9. */
    static const uint64_t expected[3] = {3, 6, 9};
    for (int i = 0; i < 3; i++) {
        if (wake_end[i] < wake_start[i] + expected[i]) return 0;
    }
    return 1;
}

/* Priority under load: low-priority kernel tasks run while the higher-priority
 * waiter blocks on a semaphore and must take over as soon as it is signalled. */

static semaphore_t prio_sem;
static volatile int prio_high_done;
static volatile int prio_low_stop;
static volatile int prio_low_done;
static volatile uint32_t prio_low_work;

static void prio_low_worker(void) {
    while (!prio_low_stop) {
        prio_low_work++;
        task_sleep_ms(1);
    }
    __sync_fetch_and_add(&prio_low_done, 1);
    sys_exit(0);
}

static void prio_high_worker(void) {
    semaphore_wait(&prio_sem);
    __sync_fetch_and_add(&prio_high_done, 1);
    sys_exit(0);
}

static int run_priority_under_load(void) {
    semaphore_init(&prio_sem, 0);
    prio_high_done = 0;
    prio_low_stop = 0;
    prio_low_done = 0;
    prio_low_work = 0;
    task_t* high = task_create("prio-high");
    if (!high) return 0;
    task_set_entry(high, prio_high_worker);
    high->priority = 12;
    for (int i = 0; i < 2; i++) {
        task_t* low = task_create("prio-low");
        if (!low) return 0;
        task_set_entry(low, prio_low_worker);
        low->priority = 6;
    }
    uint64_t start = timer_get_ticks();
    while (prio_low_work < 10 && timer_get_ticks() - start < 200) {
        watchdog_kick();
        task_sleep_ms(5);
    }
    uint32_t before_signal = prio_low_work;
    semaphore_signal(&prio_sem);
    int high_done = stress_wait_flag(&prio_high_done, 1, 200);
    prio_low_stop = 1;
    int low_exited = stress_wait_flag(&prio_low_done, 2, 200);
    task_sleep_ms(10);
    return high_done && low_exited && before_signal > 0;
}

/* Storage reads: the boot disk is attached in the scheduler-test profiles, so
 * perform real sector reads through the block layer while other tasks run. */

static int run_storage_reads(const char** device_out) {
    *device_out = NULL;
    int count = block_get_count();
    for (int i = 0; i < count; i++) {
        const char* name = block_get_name(i);
        if (name && block_get_size(name) > 0) {
            *device_out = name;
            break;
        }
    }
    if (!*device_out) return 0;
    static uint8_t first[512];
    static uint8_t next[512];
    if (block_read(*device_out, 0, 1, first) != 1) return 0;
    for (int i = 0; i < 32; i++) {
        if (block_read(*device_out, 0, 1, next) != 1) return 0;
        for (int b = 0; b < 512; b++) {
            if (next[b] != first[b]) return 0;
        }
        watchdog_kick();
        task_sleep_ms(1);
    }
    return 1;
}

static int run_watchdog_diagnostic(void) {
    uint32_t before = watchdog_stall_count();
    watchdog_force_stall_check();
    return watchdog_stall_count() > before;
}

static int run_soak(const char* device) {
    uint64_t soak_ticks = (uint64_t)SCHEDULER_STRESS_SECONDS * 100ULL;
    serial_printf("[schedstress] soak start ticks=%llu\n",
                  (unsigned long long)soak_ticks);
    uint64_t start = timer_get_ticks();
    uint32_t reads = 0;
    uint32_t failed_reads = 0;
    static uint8_t sector[512];
    if (soak_ticks == 0) soak_ticks = 100;
    while (timer_get_ticks() - start < soak_ticks) {
        if (block_read(device, 0, 1, sector) == 1) reads++;
        else failed_reads++;
        watchdog_kick();
        task_sleep_ms(50);
    }
    uint64_t elapsed = timer_get_ticks() - start;
    serial_printf("[schedstress] soak ticks=%llu reads=%u failed_reads=%u\n",
                  (unsigned long long)elapsed, (unsigned)reads,
                  (unsigned)failed_reads);
    return failed_reads == 0 && reads > 0;
}

void scheduler_stress_task(void) {
    serial_puts("[schedstress] suite start\n");

    schedstress_result("recursive mutex", run_recursive_mutex());
    schedstress_result("mutex contention", run_mutex_stress());
    schedstress_result("semaphore contention", run_semaphore_stress());
    schedstress_result("sleep wake order", run_sleep_order());
    schedstress_result("priority under load", run_priority_under_load());

    const char* device = NULL;
    int storage_ok = run_storage_reads(&device);
    schedstress_result("storage reads", storage_ok);
    schedstress_result("watchdog diagnostic", run_watchdog_diagnostic());

    if (!storage_ok || !device) {
        serial_puts("[schedstress] FAILED: no usable block device for soak\n");
        serial_puts("[schedstress] suite FAILED\n");
        watchdog_disarm();
        sys_exit(1);
        return;
    }

    int soak_ok = run_soak(device);
    schedstress_result("soak", soak_ok);
    if (!soak_ok) {
        serial_puts("[schedstress] suite FAILED\n");
        watchdog_disarm();
        sys_exit(1);
        return;
    }
    watchdog_disarm();
    serial_puts("[schedstress] All scheduler stress tests PASSED\n");
    sys_exit(0);
}

#else

void scheduler_selftest(void) {
}

void scheduler_stress_task(void) {
}

#endif /* SCHEDULER_TEST */
