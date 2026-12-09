#ifndef DRIVERS_TIME_H
#define DRIVERS_TIME_H

#include <stdint.h>
#include <stddef.h>

/*
 * P5 guest clock.
 *
 * Monotonic time is derived from the 100 Hz PIT/LAPIC tick that already drives
 * the scheduler. The wall clock is anchored once at boot from the CMOS RTC in
 * UTC and then advances with the monotonic tick. When the RTC is missing or
 * invalid the wall clock is marked unavailable: CLOCK_REALTIME fails, while
 * CLOCK_MONOTONIC and scheduling keep working.
 */

/* Read the RTC and anchor the wall clock. Logs the result and never fails the
 * boot path. Must be called after timer_init(). */
void time_init(void);

/* 1 when a valid wall-clock anchor exists. */
int time_realtime_valid(void);

/* Monotonic time since boot, in nanoseconds. Always available. */
uint64_t time_monotonic_ns(void);

/* Wall-clock time since the Unix epoch, in nanoseconds. Returns 0 on success
 * and -1 when no valid wall clock is available. */
int time_realtime_ns(uint64_t* out_ns);

/* Format unix seconds as "YYYY-MM-DD HH:MM:SS UTC". */
void time_format_utc(uint64_t unix_seconds, char* buffer, size_t size);

#endif
