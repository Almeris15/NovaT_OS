#include <task/watchdog.h>
#include <task/task.h>
#include <arch/x86_64/syscall.h>
#include <drivers/timer.h>
#include <drivers/serial.h>
#include <stdint.h>

#define WATCHDOG_CHECK_MS 100
#define WATCHDOG_STALL_TICKS 200 /* 2 s at 100 Hz */

static volatile uint64_t watchdog_last_progress;
static volatile uint32_t watchdog_stalls;
static volatile int watchdog_armed;

void watchdog_init(void) {
    watchdog_last_progress = timer_get_ticks();
    watchdog_stalls = 0;
    watchdog_armed = 1;
    serial_printf("[watchdog] armed (stall threshold=%u ticks)\n",
                  (unsigned)WATCHDOG_STALL_TICKS);
}

void watchdog_kick(void) {
    if (watchdog_armed) {
        watchdog_last_progress = timer_get_ticks();
    }
}

uint32_t watchdog_stall_count(void) {
    return watchdog_stalls;
}

void watchdog_disarm(void) {
    watchdog_armed = 0;
}

static void watchdog_dump(const char* reason) {
    uint64_t now = timer_get_ticks();
    task_t* current = task_current();
    serial_printf("[watchdog] stall detected: %s ticks=%llu last_progress=%llu "
                  "current=%s pid=%u\n",
                  reason, (unsigned long long)now,
                  (unsigned long long)watchdog_last_progress,
                  current ? current->name : "(none)",
                  current ? (unsigned)current->pid : 0u);
    task_list_all();
    watchdog_stalls++;
    watchdog_last_progress = now;
}

void watchdog_force_stall_check(void) {
    watchdog_dump("forced-selftest");
}

void watchdog_task(void) {
    while (watchdog_armed) {
        task_sleep_ms(WATCHDOG_CHECK_MS);
        if (!watchdog_armed) break;
        uint64_t now = timer_get_ticks();
        if (now > watchdog_last_progress &&
            now - watchdog_last_progress > WATCHDOG_STALL_TICKS) {
            watchdog_dump("no progress");
        }
    }
    sys_exit(0);
}
