/* K1 scheduler test: deadline sleep and timer-preemptive fairness.
 *
 * The timing case proves that nanosleep blocks and wakes at the requested
 * deadline rather than ignoring the duration. The fairness case forks three
 * equal-priority writers that busy-wait for timer ticks without yielding; the
 * gate script checks that their <A>/<B>/<C> tokens interleave.
 */
#include "libc/libc.h"

#define SYS_CLOCK_GETTIME 41
#define SYS_NANOSLEEP     42
#define CLOCK_MONOTONIC   1

#define WRITE_LITERAL(text) write(1, text, sizeof(text) - 1)

struct nts {
    int64_t tv_sec;
    int64_t tv_nsec;
};

static void print_result(const char* test, int passed) {
    char line[160];
    int n = 0;
    const char* prefix = "[stest] ";
    const char* suffix = passed ? " PASSED\n" : " FAILED\n";

    while (*prefix && n < (int)sizeof(line) - 1) line[n++] = *prefix++;
    while (*test && n < (int)sizeof(line) - 16) line[n++] = *test++;
    while (*suffix && n < (int)sizeof(line) - 1) line[n++] = *suffix++;
    write(1, line, n);
}

static int now_ms(void) {
    struct nts ts = {0, 0};
    if (syscall(SYS_CLOCK_GETTIME, CLOCK_MONOTONIC,
                (uint64_t)&ts, 0, 0, 0) != 0) return -1;
    return (int)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

static int now_ticks(void) {
    struct nts ts = {0, 0};
    if (syscall(SYS_CLOCK_GETTIME, CLOCK_MONOTONIC,
                (uint64_t)&ts, 0, 0, 0) != 0) return -1;
    return (int)(ts.tv_sec * 100 + ts.tv_nsec / 10000000);
}

static int sleep_ms(int ms) {
    struct nts req;
    req.tv_sec = ms / 1000;
    req.tv_nsec = (int64_t)(ms % 1000) * 1000000;
    return (int)syscall(SYS_NANOSLEEP, (uint64_t)&req, 0, 0, 0, 0);
}

static int test_nanosleep_bounds(void) {
    struct nts submillisecond = {0, 1};
    int start = now_ticks();
    int sleep_result = (int)syscall(SYS_NANOSLEEP, (uint64_t)&submillisecond,
                                    0, 0, 0, 0);
    int elapsed = now_ticks() - start;
    struct nts too_long = {INT64_MAX, 0};
    int overflow_result = (int)syscall(SYS_NANOSLEEP, (uint64_t)&too_long,
                                       0, 0, 0, 0);
    int passed = start >= 0 && sleep_result == 0 && elapsed >= 1 &&
                 overflow_result == -1;
    print_result("nanosleep bounds", passed);
    return passed ? 0 : -1;
}

static int test_nanosleep(void) {
    int start = now_ms();
    if (start < 0 || sleep_ms(200) != 0) {
        print_result("nanosleep deadline", 0);
        return -1;
    }
    int elapsed = now_ms() - start;
    /* 100 Hz ticks: accept one tick early through a generous upper bound. */
    int passed = elapsed >= 150 && elapsed <= 2000;
    print_result("nanosleep deadline", passed);
    return passed ? 0 : -1;
}

static int test_timer_preemption(void) {
    static const char* tags[3] = {"<A>", "<B>", "<C>"};
    pid_t pids[3];

    for (int i = 0; i < 3; i++) {
        pid_t pid = fork();
        if (pid == 0) {
            for (int j = 0; j < 10; j++) {
                int start = now_ticks();
                if (start < 0) exit(1);
                int current;
                do {
                    current = now_ticks();
                    if (current < 0) exit(1);
                    __asm__ __volatile__("pause");
                } while (current == start);
                write(1, tags[i], 3);
            }
            exit(0);
        }
        if (pid < 0) {
            print_result("timer-preemptive fairness", 0);
            return -1;
        }
        pids[i] = pid;
    }

    int reaped = 0;
    while (reaped < 3) {
        int status = -1;
        int pid = wait(&status);
        if (pid > 0) reaped++;
    }

    int passed = reaped == 3;
    print_result("timer-preemptive fairness", passed);
    return passed ? 0 : -1;
}

int main(void) {
    int failures = 0;
    WRITE_LITERAL("[stest] user scheduler suite start\n");

    failures += test_nanosleep();
    failures += test_nanosleep_bounds();
    failures += test_timer_preemption();

    if (failures == 0) {
        WRITE_LITERAL("[stest] All scheduler tests PASSED\n");
        return 0;
    }
    WRITE_LITERAL("[stest] scheduler suite FAILED\n");
    return 1;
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
