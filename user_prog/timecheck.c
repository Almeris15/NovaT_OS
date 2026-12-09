/* P5/G13: user-mode clock interface check.
 *
 * CLOCK_REALTIME must decode a plausible wall clock when the kernel had a valid
 * RTC at boot. CLOCK_MONOTONIC must advance across a sleep regardless of
 * whether the wall clock is available. Runs from /bin in the vm-time gate.
 */

#include "libc/libc.h"

#define SYS_CLOCK_GETTIME 41
#define SYS_NANOSLEEP     42

#define CLOCK_REALTIME    0
#define CLOCK_MONOTONIC   1

#define NS_PER_SEC 1000000000LL
#define UNIX_2020_01_01 1577836800LL

#define WRITE_LITERAL(text) write(1, text, sizeof(text) - 1)

struct nts {
    int64_t tv_sec;
    int64_t tv_nsec;
};

static int get_time(int clock_id, struct nts* out) {
    if (syscall(SYS_CLOCK_GETTIME, (uint64_t)clock_id,
                (uint64_t)out, 0, 0, 0) != 0) {
        return -1;
    }
    if (out->tv_nsec < 0 || out->tv_nsec >= NS_PER_SEC) return -1;
    return 0;
}

static int64_t to_ns(const struct nts* ts) {
    return ts->tv_sec * NS_PER_SEC + ts->tv_nsec;
}

int main(void) {
    int failures = 0;

    struct nts realtime = {0, 0};
    if (get_time(CLOCK_REALTIME, &realtime) != 0) {
        WRITE_LITERAL("[timecheck] realtime SKIP (no RTC)\n");
    } else if (realtime.tv_sec < UNIX_2020_01_01) {
        WRITE_LITERAL("[timecheck] realtime FAIL\n");
        failures++;
    } else {
        WRITE_LITERAL("[timecheck] realtime PASS\n");
    }

    struct nts before = {0, 0};
    struct nts after = {0, 0};
    struct nts request = {0, 250000000};
    int monotonic_ok = get_time(CLOCK_MONOTONIC, &before) == 0;
    if (monotonic_ok) {
        monotonic_ok = syscall(SYS_NANOSLEEP, (uint64_t)&request,
                               0, 0, 0, 0) == 0;
    }
    if (monotonic_ok) {
        monotonic_ok = get_time(CLOCK_MONOTONIC, &after) == 0;
    }
    if (monotonic_ok) {
        int64_t delta = to_ns(&after) - to_ns(&before);
        monotonic_ok = delta >= 150000000LL && delta <= 3000000000LL;
    }

    if (monotonic_ok) {
        WRITE_LITERAL("[timecheck] monotonic PASS\n");
    } else {
        WRITE_LITERAL("[timecheck] monotonic FAIL\n");
        failures++;
    }

    if (failures != 0) {
        WRITE_LITERAL("[timecheck] FAIL\n");
        return 1;
    }
    WRITE_LITERAL("[timecheck] PASS\n");
    return 0;
}

__attribute__((naked, used)) void _start(void) {
    __asm__ __volatile__(
        "andq $-16, %rsp\n\t"
        "xorl %edi, %edi\n\t"
        "xorl %esi, %esi\n\t"
        "call main\n\t"
        "movl %eax, %edi\n\t"
        "xorl %eax, %eax\n\t"
        "syscall\n\t"
        "1: jmp 1b\n\t");
}
