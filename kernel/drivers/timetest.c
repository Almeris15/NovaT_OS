/* P5/G13: guest clock self-test.
 *
 * Runs as a kernel task after the scheduler starts, so task_sleep_ms() depends
 * on real PIT/LAPIC interrupt delivery. It checks monotonic advance, wall-clock
 * sanity, and wall-clock advance. The invalid-RTC build (VM_TIME_TEST_RTC_FAULT)
 * requires the wall-clock checks to skip cleanly while monotonic time keeps
 * working.
 */

#include <drivers/timetest.h>

#ifndef VM_TIME_TEST
#define VM_TIME_TEST 0
#endif

#if VM_TIME_TEST

#include <drivers/time.h>
#include <drivers/timer.h>
#include <drivers/serial.h>
#include <stdint.h>

#define UNIX_2020_01_01 1577836800ULL

static int failures;

static void check(const char* name, int ok) {
    serial_printf("[vm-time-test] %s %s\n", name, ok ? "PASS" : "FAIL");
    if (!ok) failures++;
}

void vm_time_selftest_task(void) {
    uint64_t start_ticks = timer_get_ticks();
    timer_sleep_ms(250);
    uint64_t end_ticks = timer_get_ticks();
    uint64_t elapsed_ms = (end_ticks - start_ticks) * 10ULL;
    check("monotonic", end_ticks > start_ticks &&
                       elapsed_ms >= 100ULL && elapsed_ms <= 3000ULL);

    if (!time_realtime_valid()) {
        serial_puts("[vm-time-test] rtc SKIP (wall clock unavailable)\n");
    } else {
        uint64_t wall_ns = 0;
        uint64_t wall_seconds = 0;
        char stamp[32];
        int wall_ok = time_realtime_ns(&wall_ns) == 0;
        if (wall_ok) {
            wall_seconds = wall_ns / 1000000000ULL;
            time_format_utc(wall_seconds, stamp, sizeof(stamp));
        }
        check("rtc", wall_ok && wall_seconds >= UNIX_2020_01_01);
        if (wall_ok) {
            serial_printf("[vm-time-test] wall %s\n", stamp);
        }

        uint64_t before = 0;
        uint64_t after = 0;
        int advance_ok = time_realtime_ns(&before) == 0;
        timer_sleep_ms(1100);
        advance_ok = advance_ok && time_realtime_ns(&after) == 0;
        uint64_t advanced = (advance_ok && after > before) ? after - before : 0;
        check("realtime", advance_ok &&
                          advanced >= 500000000ULL &&
                          advanced <= 3000000000ULL);
    }

    serial_printf("[vm-time-test] %s\n", failures == 0 ? "PASS" : "FAIL");
    for (;;) {
        timer_sleep_ms(1000);
    }
}

#else

void vm_time_selftest_task(void) {
}

#endif
