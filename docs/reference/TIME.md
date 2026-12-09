# Guest clock and time (P5/G13)

NovaT_OS exposes two clocks:

| Clock | Source | Availability |
| ----- | ------ | ------------ |
| Monotonic | 100 Hz PIT (`pc`) or LAPIC timer (`q35`) tick | Always |
| Wall clock (UTC) | CMOS/MC146818 RTC read once at boot, then advanced by the monotonic tick | Only when the boot read produced a plausible time |

The wall clock is a boot-time anchor plus elapsed ticks. There is no periodic
RTC resynchronization, no NTP, and no timezone database: values are UTC because
the supported QEMU profiles use QEMU's default `-rtc base=utc`.

## Boot behavior

`time_init()` runs after `timer_init()` and after ACPI discovery, so the tick
source exists and the FADT can name the RTC century register. It:

1. Reads the RTC twice and retries while the update-in-progress bit is set, so a
   tick landing mid-read cannot produce a torn timestamp.
2. Decodes BCD or binary fields and 12- or 24-hour mode, and uses the FADT
   century register (falling back to register `0x32`).
3. Rejects implausible fields (year outside 1970-2199, invalid month/day,
   impossible hour/minute/second, malformed BCD).
4. Records the resulting Unix time as the wall-clock anchor and logs
   `[time] wall clock YYYY-MM-DD HH:MM:SS UTC (unix=...)`.

When the read fails, the kernel logs
`[time] RTC unavailable; wall clock disabled (monotonic time unaffected)`,
records the optional `rtc` boot subsystem as not present, and continues booting.

## Interfaces

Kernel API (`kernel/include/drivers/time.h`):

| Function | Behavior |
| -------- | -------- |
| `time_init()` | Anchor the wall clock from the RTC; never fails boot |
| `time_realtime_valid()` | 1 when a valid wall-clock anchor exists |
| `time_monotonic_ns()` | Nanoseconds since boot; always succeeds |
| `time_realtime_ns(uint64_t*)` | Unix nanoseconds; returns -1 without a valid anchor |
| `time_format_utc()` | Format Unix seconds as `YYYY-MM-DD HH:MM:SS UTC` |

User ABI (`SYS_CLOCK_GETTIME`, syscall 41) accepts
`CLOCK_REALTIME` (0), `CLOCK_MONOTONIC` (1), `CLOCK_MONOTONIC_RAW` (4), and
`CLOCK_BOOTTIME` (7):

- `CLOCK_REALTIME` returns -1 when no valid wall clock exists. A program must
  treat that as "time unknown", not as an epoch of zero.
- The monotonic IDs always return elapsed time and cannot regress.
- Unknown clock IDs return -1.

The shell `date` command prints the UTC wall clock (or `Date: unavailable`) and
the uptime derived from the same tick counter.

## Test gate

`make vm-time-test` (G13) builds two images and boots three profiles:

1. `pc` and `q35` with a normal clock. The kernel self-test task runs after the
   scheduler starts and requires:
   - `[vm-time-test] monotonic PASS`: a 250 ms sleep advances the tick counter by
     a bounded amount.
   - `[vm-time-test] rtc PASS` and `realtime PASS`: the wall clock is after
     2020-01-01 and advances by roughly the slept duration.
   - `[vm-time-test] PASS`.
   The harness then injects `date` (expects `Date: 20..` and `UTC`) and
   `exec /bin/timecheck`, which repeats the wall-clock and monotonic checks from
   ring 3 and requires `[timecheck] PASS`.
2. `pc` with `VM_TIME_TEST_RTC_FAULT=1`, which skips the RTC read at build time.
   The kernel must log the invalid-RTC diagnostic, still pass the monotonic
   self-test, mark the wall clock as skipped, and reach the shell. `date` must say
   `Date: unavailable`, and `/bin/timecheck` must report
   `realtime SKIP (no RTC)` while its monotonic check still passes.

The gate also proves the clock does not regress the timer path: the self-test
uses `timer_sleep_ms()`, so it only passes when real interrupts are delivered.
Run `make interrupt-test` and `make scheduler-test` alongside it when changing
tick handling.

## Known limitations

- The wall clock is anchored once. It can drift from the host over long runs and
  does not follow host suspend/resume or NTP adjustments.
- QEMU's RTC reflects the host at guest start; changing the host clock does not
  change the guest wall clock.
- Only UTC is represented. There is no local-time or timezone support, no RTC
  write/`settime` path, and no paravirtual clock device.
- Physical-machine RTC behavior is unverified; only the `pc` and `q35` QEMU
  profiles are covered.
- Timer ticks are not a high-resolution clock: values advance in 10 ms steps.
