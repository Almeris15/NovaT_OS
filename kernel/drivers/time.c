/* P5: monotonic and wall-clock timekeeping. */

#include <drivers/time.h>
#include <drivers/timer.h>
#include <drivers/rtc.h>
#include <drivers/serial.h>
#include <lib/string.h>

#ifndef VM_TIME_TEST_RTC_FAULT
#define VM_TIME_TEST_RTC_FAULT 0
#endif

#define TIMER_TICKS_PER_SECOND 100ULL
#define TIMER_NS_PER_TICK (1000000000ULL / TIMER_TICKS_PER_SECOND)

static int realtime_valid;
static uint64_t realtime_base_unix;
static uint64_t realtime_base_tick;

void time_init(void) {
    realtime_valid = 0;
    realtime_base_unix = 0;
    realtime_base_tick = timer_get_ticks();

#if VM_TIME_TEST_RTC_FAULT
    /* Build-only fault injection: prove that a missing wall clock is reported
     * and ignored without blocking boot or breaking monotonic time. */
    serial_puts("[time] RTC unavailable (fault injection); wall clock disabled "
                "(monotonic time unaffected)\n");
#else
    uint64_t unix_seconds = 0;
    if (rtc_read_unix(&unix_seconds) == 0) {
        char stamp[32];
        realtime_valid = 1;
        realtime_base_unix = unix_seconds;
        time_format_utc(unix_seconds, stamp, sizeof(stamp));
        serial_printf("[time] wall clock %s (unix=%llu)\n", stamp,
                      (unsigned long long)unix_seconds);
    } else {
        serial_puts("[time] RTC unavailable; wall clock disabled "
                    "(monotonic time unaffected)\n");
    }
#endif
}

int time_realtime_valid(void) {
    return realtime_valid;
}

uint64_t time_monotonic_ns(void) {
    return timer_get_ticks() * TIMER_NS_PER_TICK;
}

int time_realtime_ns(uint64_t* out_ns) {
    if (!out_ns || !realtime_valid) return -1;

    uint64_t ticks = timer_get_ticks();
    uint64_t elapsed = (ticks >= realtime_base_tick)
        ? ticks - realtime_base_tick
        : 0;
    *out_ns = realtime_base_unix * 1000000000ULL
            + elapsed * TIMER_NS_PER_TICK;
    return 0;
}

static void civil_from_days(int64_t days, int* year, unsigned* month,
                            unsigned* day) {
    int64_t z = days + 719468;
    int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    unsigned doe = (unsigned)(z - era * 146097);
    unsigned yoe = (doe - doe / 1460u + doe / 36524u - doe / 146096u) / 365u;
    int64_t y = (int64_t)yoe + era * 400;
    unsigned doy = doe - (365u * yoe + yoe / 4u - yoe / 100u);
    unsigned mp = (5u * doy + 2u) / 153u;
    unsigned d = doy - (153u * mp + 2u) / 5u + 1u;
    unsigned m = mp + (mp < 10u ? 3u : (unsigned)-9);

    *year = (int)(y + (m <= 2u));
    *month = m;
    *day = d;
}

void time_format_utc(uint64_t unix_seconds, char* buffer, size_t size) {
    if (!buffer || size == 0) return;

    int64_t days = (int64_t)(unix_seconds / 86400ULL);
    uint32_t second_of_day = (uint32_t)(unix_seconds % 86400ULL);
    int year;
    unsigned month, day;

    civil_from_days(days, &year, &month, &day);
    snprintf(buffer, size, "%04d-%02u-%02u %02u:%02u:%02u UTC",
             year, month, day,
             second_of_day / 3600u,
             (second_of_day % 3600u) / 60u,
             second_of_day % 60u);
}
