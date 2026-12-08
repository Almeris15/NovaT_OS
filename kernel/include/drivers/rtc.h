#ifndef DRIVERS_RTC_H
#define DRIVERS_RTC_H

#include <stdint.h>

/*
 * MC146818-compatible CMOS real-time clock (ports 0x70/0x71).
 *
 * The reader handles BCD/binary mode, 12/24-hour mode, the update-in-progress
 * flag, and the ACPI FADT century register. Values are reported as UTC because
 * the supported VM profiles use QEMU's default `-rtc base=utc`; there is no
 * timezone database or local-time conversion.
 */

typedef struct {
    uint16_t year;   /* full year, e.g. 2026 */
    uint8_t month;   /* 1..12 */
    uint8_t day;     /* 1..31 */
    uint8_t hour;    /* 0..23, UTC */
    uint8_t minute;  /* 0..59 */
    uint8_t second;  /* 0..59 */
} rtc_time_t;

/* Read and validate the RTC. Returns 0 on success, -1 when the clock is
 * unavailable or its fields are implausible. */
int rtc_read(rtc_time_t* out);

/* Read the RTC and convert it to seconds since the Unix epoch (UTC). */
int rtc_read_unix(uint64_t* out_seconds);

#endif
