/* P5: CMOS/MC146818 real-time clock reader.
 *
 * The supported VM profiles expose the RTC at the legacy ports and QEMU's
 * default `-rtc base=utc` keeps the fields in UTC. Reads are tolerant of the
 * two update modes (BCD or binary, 12- or 24-hour) and of the RTC updating
 * while it is being read.
 */

#include <drivers/rtc.h>
#include <drivers/acpi.h>
#include <lib/string.h>

#define CMOS_INDEX_PORT 0x70
#define CMOS_DATA_PORT  0x71

#define RTC_REG_SECONDS  0x00
#define RTC_REG_MINUTES  0x02
#define RTC_REG_HOURS    0x04
#define RTC_REG_DAY      0x07
#define RTC_REG_MONTH    0x08
#define RTC_REG_YEAR     0x09
#define RTC_REG_STATUS_A 0x0A
#define RTC_REG_STATUS_B 0x0B
#define RTC_CENTURY_FALLBACK 0x32

#define RTC_STATUS_A_UIP 0x80
#define RTC_STATUS_B_24H 0x02
#define RTC_STATUS_B_BIN 0x04

#define RTC_MAX_ATTEMPTS 5
#define RTC_UIP_SPIN_LIMIT 1000000u

typedef struct {
    uint8_t seconds;
    uint8_t minutes;
    uint8_t hours;
    uint8_t day;
    uint8_t month;
    uint8_t year;
    uint8_t century;
    uint8_t status_b;
    uint8_t have_century;
} raw_rtc_t;

static inline void outb(uint16_t port, uint8_t value) {
    __asm__ __volatile__("outb %0, %1" : : "a" (value), "Nd" (port));
}

static inline uint8_t inb(uint16_t port) {
    uint8_t value;
    __asm__ __volatile__("inb %1, %0" : "=a" (value) : "Nd" (port));
    return value;
}

static uint8_t cmos_read(uint8_t reg) {
    outb(CMOS_INDEX_PORT, reg & 0x7F);
    return inb(CMOS_DATA_PORT);
}

/* ACPI advertises the century register in the FADT; fall back to the
 * QEMU/Bochs-compatible 0x32 when the table does not name one. */
static uint8_t century_register(void) {
    fadt_t* fadt = acpi_get_fadt();
    if (fadt && fadt->century != 0 && fadt->century != 0xFF) {
        return fadt->century;
    }
    return RTC_CENTURY_FALLBACK;
}

static int wait_for_update(void) {
    for (uint32_t i = 0; i < RTC_UIP_SPIN_LIMIT; i++) {
        if ((cmos_read(RTC_REG_STATUS_A) & RTC_STATUS_A_UIP) == 0) return 0;
    }
    return -1;
}

static int read_raw(raw_rtc_t* out) {
    if (wait_for_update() != 0) return -1;

    out->seconds = cmos_read(RTC_REG_SECONDS);
    out->minutes = cmos_read(RTC_REG_MINUTES);
    out->hours = cmos_read(RTC_REG_HOURS);
    out->day = cmos_read(RTC_REG_DAY);
    out->month = cmos_read(RTC_REG_MONTH);
    out->year = cmos_read(RTC_REG_YEAR);
    out->status_b = cmos_read(RTC_REG_STATUS_B);

    uint8_t reg = century_register();
    out->century = 0;
    out->have_century = 0;
    if (reg != 0) {
        uint8_t century = cmos_read(reg);
        if (century != 0x00 && century != 0xFF) {
            out->century = century;
            out->have_century = 1;
        }
    }
    return 0;
}

static int decode_value(uint8_t raw, int binary, uint8_t* out) {
    if (binary) {
        *out = raw;
        return 0;
    }
    uint8_t high = (uint8_t)(raw >> 4);
    uint8_t low = (uint8_t)(raw & 0x0F);
    if (high > 9 || low > 9) return -1;
    *out = (uint8_t)(high * 10 + low);
    return 0;
}

static int is_leap_year(int year) {
    return (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
}

static int days_in_month(int year, int month) {
    static const uint8_t days[] = {
        31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31,
    };
    if (month == 2 && is_leap_year(year)) return 29;
    return days[month - 1];
}

static int decode(const raw_rtc_t* raw, rtc_time_t* out) {
    int binary = (raw->status_b & RTC_STATUS_B_BIN) != 0;
    int mode_24h = (raw->status_b & RTC_STATUS_B_24H) != 0;

    uint8_t seconds, minutes, hours, day, month, year;
    if (decode_value(raw->seconds, binary, &seconds) != 0 ||
        decode_value(raw->minutes, binary, &minutes) != 0 ||
        decode_value(raw->day, binary, &day) != 0 ||
        decode_value(raw->month, binary, &month) != 0 ||
        decode_value(raw->year, binary, &year) != 0) {
        return -1;
    }

    uint8_t hour_field = raw->hours;
    int pm = 0;
    if (!mode_24h) {
        pm = (hour_field & 0x80) != 0;
        hour_field = (uint8_t)(hour_field & 0x7F);
    }
    if (decode_value(hour_field, binary, &hours) != 0) return -1;
    if (!mode_24h) {
        if (pm && hours < 12) hours = (uint8_t)(hours + 12);
        if (!pm && hours == 12) hours = 0;
    }

    int century = -1;
    if (raw->have_century) {
        uint8_t decoded_century;
        if (decode_value(raw->century, binary, &decoded_century) == 0 &&
            decoded_century >= 19 && decoded_century <= 99) {
            century = decoded_century;
        }
    }

    int full_year = (century >= 0)
        ? century * 100 + year
        : (year < 70 ? 2000 + year : 1900 + year);

    if (full_year < 1970 || full_year > 2199) return -1;
    if (month < 1 || month > 12) return -1;
    if (day < 1 || day > days_in_month(full_year, month)) return -1;
    if (hours > 23 || minutes > 59 || seconds > 59) return -1;

    out->year = (uint16_t)full_year;
    out->month = month;
    out->day = day;
    out->hour = hours;
    out->minute = minutes;
    out->second = seconds;
    return 0;
}

int rtc_read(rtc_time_t* out) {
    if (!out) return -1;

    raw_rtc_t first;
    raw_rtc_t second;
    int stable = 0;

    /* Compare two complete reads so a tick landing mid-sequence is retried
     * instead of producing a torn time. */
    for (int attempt = 0; attempt < RTC_MAX_ATTEMPTS; attempt++) {
        if (read_raw(&first) != 0 || read_raw(&second) != 0) return -1;
        if (memcmp(&first, &second, sizeof(first)) == 0) {
            stable = 1;
            break;
        }
    }
    if (!stable) return -1;

    return decode(&second, out);
}

/* Days since 1970-01-01 for a proleptic Gregorian date (Howard Hinnant's
 * days_from_civil), avoiding any floating point. */
static int64_t days_from_civil(int year, unsigned month, unsigned day) {
    int y = year - (month <= 2);
    int era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153u * (month + (month > 2 ? (unsigned)-3 : 9u)) + 2u) / 5u
                   + day - 1u;
    unsigned doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
    return (int64_t)era * 146097 + (int64_t)doe - 719468;
}

int rtc_read_unix(uint64_t* out_seconds) {
    if (!out_seconds) return -1;

    rtc_time_t time;
    if (rtc_read(&time) != 0) return -1;

    int64_t days = days_from_civil(time.year, time.month, time.day);
    if (days < 0) return -1;
    uint64_t seconds = (uint64_t)days * 86400ULL
                     + (uint64_t)time.hour * 3600ULL
                     + (uint64_t)time.minute * 60ULL
                     + (uint64_t)time.second;
    *out_seconds = seconds;
    return 0;
}
