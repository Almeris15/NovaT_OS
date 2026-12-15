/* K0 user-mode memory-hardening fault-injection suite.
 *
 * Each destructive case runs in a child process. The parent verifies the
 * signal-derived exit status so a fault in one case cannot take down the
 * kernel or abort the remaining cases.
 */
#include "libc/libc.h"

#define SIGSEGV_STATUS 139
#define SIGBUS_STATUS  135

#define WRITE_LITERAL(text) write(1, text, sizeof(text) - 1)

static void print_result(const char* test, int passed) {
    /* Build the whole line before writing so a concurrent serial message
     * cannot split a gate marker. */
    char line[160];
    int n = 0;
    const char* prefix = "[memtest] ";
    const char* suffix = passed ? " PASSED\n" : " FAILED\n";

    while (*prefix && n < (int)sizeof(line) - 1) line[n++] = *prefix++;
    while (*test && n < (int)sizeof(line) - 16) line[n++] = *test++;
    while (*suffix && n < (int)sizeof(line) - 1) line[n++] = *suffix++;
    write(1, line, n);
}

static int wait_child(int pid) {
    int status = -1;
    int waited;
    do {
        waited = wait(&status);
    } while (waited == 0);
    if (waited != pid) return -1;
    return status;
}

static int expect_signal(void (*scenario)(void), int signal, const char* name) {
    int pid = fork();
    if (pid == 0) {
        scenario();
        /* Reaching here means the fault was not delivered. */
        exit(0);
    }
    if (pid < 0) {
        print_result(name, 0);
        return -1;
    }

    int status = wait_child(pid);
    int passed = (status == 128 + signal);
    print_result(name, passed);
    return passed ? 0 : -1;
}

static void child_guard_page(void) {
    volatile char* guard_page =
        (volatile char*)(0x7FFFFFF000ULL - 8ULL * 1024 * 1024);
    *guard_page = 1;
}

static void child_unmapped_read(void) {
    volatile uint64_t value =
        *(volatile uint64_t*)0x0000700000000000ULL;
    (void)value;
}

static void child_kernel_pointer(void) {
    /* A ring-3 load from the kernel half must terminate the task with
     * SIGSEGV; it must never enter the kernel's panic path. */
    volatile uint64_t value =
        *(volatile uint64_t*)0xFFFF800000000000ULL;
    (void)value;
}

static void child_nx_violation(void) {
    void* page = mmap((void*)0x5300000000ULL, 4096,
                      PROT_READ | PROT_WRITE,
                      MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
    if (page == MAP_FAILED) exit(2);

    /* A plain "ret" is enough; the fetch itself must fault because the page
     * was mapped without PROT_EXEC and therefore carries the NX bit. */
    *(volatile unsigned char*)page = 0xC3;
    ((void (*)(void))page)();
}

static int test_syscall_kernel_pointer(void) {
    const char* test = "syscall kernel pointer rejected";
    int passed = 1;

    if (write(1, (const void*)0xFFFF800000000000ULL, 8) != -1) passed = 0;
    if (read(0, (void*)0xFFFF800000000000ULL, 8) != -1) passed = 0;
    if (mmap((void*)0x0000800000000000ULL, 4096,
             PROT_READ | PROT_WRITE,
             MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) != MAP_FAILED) {
        passed = 0;
    }

    print_result(test, passed);
    return passed ? 0 : -1;
}

static int test_wx_rejection(void) {
    const char* test = "writable+executable mapping rejected";
    int passed = 1;

    if (mmap((void*)0x5400000000ULL, 4096,
             PROT_READ | PROT_WRITE | PROT_EXEC,
             MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) != MAP_FAILED) {
        passed = 0;
    }

    void* page = mmap((void*)0x5500000000ULL, 4096,
                      PROT_READ | PROT_WRITE,
                      MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
    if (page == MAP_FAILED) {
        passed = 0;
    } else if (mprotect(page, 4096,
                        PROT_READ | PROT_WRITE | PROT_EXEC) != -1) {
        passed = 0;
    } else if (munmap(page, 4096) != 0) {
        passed = 0;
    }

    print_result(test, passed);
    return passed ? 0 : -1;
}

static int test_duplicate_munmap(void) {
    const char* test = "duplicate munmap and page reuse";
    int passed = 1;
    void* const addr = (void*)0x5200000000ULL;

    void* page = mmap(addr, 4096, PROT_READ | PROT_WRITE,
                      MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
    if (page != addr) {
        passed = 0;
    } else {
        *(volatile uint64_t*)page = 0xA5A5A5A5ULL;
        if (munmap(page, 4096) != 0) passed = 0;
        /* The second release must be a harmless no-op, not a double free. */
        if (munmap(page, 4096) != 0) passed = 0;
        /* Reusing the address must yield a fresh zero-filled frame. */
        void* reused = mmap(addr, 4096, PROT_READ | PROT_WRITE,
                            MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
        if (reused != addr || *(volatile uint64_t*)reused != 0) {
            passed = 0;
        } else if (munmap(reused, 4096) != 0) {
            passed = 0;
        }
    }

    print_result(test, passed);
    return passed ? 0 : -1;
}

static void child_oom(void) {
    /* Consume every free frame in 4 KiB mappings. When mmap finally fails,
     * make one more attempt succeed so the failed mapping's rollback cannot
     * leave a spare frame behind for the following demand fault. */
    for (int i = 0; i < 200000; i++) {
        void* page = mmap(NULL, 4096, PROT_READ | PROT_WRITE,
                          MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (page == MAP_FAILED) {
            WRITE_LITERAL("[memtest] mmap OOM returned MAP_FAILED PASSED\n");
            for (int retry = 0; retry < 256; retry++) {
                void* extra = mmap(NULL, 4096, PROT_READ | PROT_WRITE,
                                   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
                if (extra != MAP_FAILED) {
                    *(volatile char*)extra = 1;
                    break;
                }
            }
            /* The lowest valid stack page is not mapped yet. Demand paging
             * must return SIGBUS when no frame is available. */
            *(volatile char*)0x7FFF800000ULL = 0x5A;
            WRITE_LITERAL("[memtest] demand stack OOM FAILED\n");
            exit(0);
        }
        *(volatile char*)page = 1;
    }

    WRITE_LITERAL("[memtest] mmap OOM not reached FAILED\n");
    exit(0);
}

/* Consume every free frame, then write to an inherited CoW page. The CoW copy
 * needs one frame, so an exhausted allocator must terminate the task with
 * SIGBUS instead of dereferencing a null frame. */
static void child_cow_oom(uint64_t addr) {
    for (int i = 0; i < 200000; i++) {
        void* page = mmap(NULL, 4096, PROT_READ | PROT_WRITE,
                          MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (page == MAP_FAILED) {
            WRITE_LITERAL("[memtest] mmap OOM returned MAP_FAILED PASSED\n");
            for (int retry = 0; retry < 256; retry++) {
                void* extra = mmap(NULL, 4096, PROT_READ | PROT_WRITE,
                                   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
                if (extra != MAP_FAILED) {
                    *(volatile char*)extra = 1;
                    break;
                }
            }
            *(volatile char*)addr = 0x5A;
            WRITE_LITERAL("[memtest] CoW OOM FAILED\n");
            exit(0);
        }
        *(volatile char*)page = 1;
    }

    WRITE_LITERAL("[memtest] CoW OOM not reached FAILED\n");
    exit(0);
}

/* After the victim is reaped, its frames and page tables must be reusable. */
static int check_post_oom_recovery(const char* name) {
    enum { RECOVERY_PAGES = 8 };
    void* pages[RECOVERY_PAGES];
    int passed = 1;

    for (int i = 0; i < RECOVERY_PAGES; i++) {
        pages[i] = mmap(NULL, 4096, PROT_READ | PROT_WRITE,
                        MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (pages[i] == MAP_FAILED) {
            passed = 0;
            pages[i] = NULL;
            break;
        }
        *(volatile char*)pages[i] = (char)i;
    }
    for (int i = 0; i < RECOVERY_PAGES; i++) {
        if (pages[i]) munmap(pages[i], 4096);
    }

    print_result(name, passed);
    return passed ? 0 : -1;
}

static int test_cow_oom(void) {
    void* const addr = (void*)0x5600000000ULL;
    void* page = mmap(addr, 4096, PROT_READ | PROT_WRITE,
                      MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
    if (page != addr) {
        print_result("CoW OOM SIGBUS", 0);
        return -1;
    }
    *(volatile char*)page = 0x11;

    int pid = fork();
    if (pid == 0) child_cow_oom((uint64_t)page);
    if (pid < 0) {
        munmap(page, 4096);
        print_result("CoW OOM SIGBUS", 0);
        return -1;
    }

    int status = wait_child(pid);
    munmap(page, 4096);
    int passed = (status == SIGBUS_STATUS);
    print_result("CoW OOM SIGBUS", passed);
    return passed ? 0 : -1;
}

static int test_oom(void) {
    int pid = fork();
    if (pid == 0) child_oom();
    if (pid < 0) {
        print_result("demand stack OOM SIGBUS", 0);
        return -1;
    }

    int status = wait_child(pid);
    int passed = (status == SIGBUS_STATUS);
    print_result("demand stack OOM SIGBUS", passed);
    return passed ? 0 : -1;
}

int main(void) {
    int failures = 0;

    WRITE_LITERAL("[memtest] user fault-injection suite start\n");

    failures += expect_signal(child_guard_page, 11, "guard page SIGSEGV");
    failures += expect_signal(child_unmapped_read, 11, "unmapped read SIGSEGV");
    failures += expect_signal(child_kernel_pointer, 11, "kernel pointer SIGSEGV");
    failures += test_syscall_kernel_pointer();
    failures += expect_signal(child_nx_violation, 11, "NX violation SIGSEGV");
    failures += test_wx_rejection();
    failures += test_duplicate_munmap();
    failures += test_oom();
    failures += check_post_oom_recovery("post-OOM frame reclamation");
    failures += test_cow_oom();
    failures += check_post_oom_recovery("post-OOM frame reclamation after CoW");

    if (failures == 0) {
        WRITE_LITERAL("[memtest] All memory-hardening tests PASSED\n");
        return 0;
    }

    WRITE_LITERAL("[memtest] memory-hardening suite FAILED\n");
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
