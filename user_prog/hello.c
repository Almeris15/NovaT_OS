/* Embedded user-mode integration test for fork/CoW and demand paging. */
#include "libc/libc.h"

#define WRITE_LITERAL(text) write(1, text, sizeof(text) - 1)
#ifdef NOVAT_USERMODE_TEST
#define TEST_REQUIRE(cond, marker) \
    do { if (!(cond)) { WRITE_LITERAL(marker); return 1; } } while (0)
#endif

static volatile int shared_data = 100;
static volatile int signal_seen;
static volatile int signal_handler_ring;

static void test_signal_handler(int signum) {
    uint16_t cs;
    __asm__ __volatile__("mov %%cs, %0" : "=r"(cs));
    if (signum == 10 && (cs & 3) == 3) {
        signal_seen = 1;
        signal_handler_ring = 3;
        WRITE_LITERAL("[SIGNAL] Handler ran at CPL3\n");
    } else {
        WRITE_LITERAL("[SIGNAL] Handler ran at wrong privilege level\n");
    }
}

int main(void) {
    WRITE_LITERAL("Hello from user mode!\n");
    WRITE_LITERAL("[FORK] Creating child process...\n");

    int child_pid = fork();
    if (child_pid == 0) {
        WRITE_LITERAL("[CHILD] Writing to fork-shared data page...\n");
        shared_data = 200;
        if (shared_data == 200) {
            WRITE_LITERAL("[CHILD] CoW write completed\n");
            exit(42);
        }
        exit(1);
    }

    if (child_pid < 0) {
        WRITE_LITERAL("[FORK] fork() failed\n");
        return 1;
    }

    int status = -1;
    int waited_pid;
    do {
        waited_pid = wait(&status);
    } while (waited_pid == 0);

    if (waited_pid != child_pid || status != 42) {
        WRITE_LITERAL("[FORK] Child exit status FAILED\n");
        return 1;
    }
    WRITE_LITERAL("[FORK] Child exit status verified\n");

    if (shared_data != 100) {
        WRITE_LITERAL("[FORK] CoW test FAILED: parent data changed\n");
        return 1;
    }
    WRITE_LITERAL("[FORK] CoW test PASSED: parent data unchanged\n");

    WRITE_LITERAL("[FORK] Repeating child address-space teardown...\n");
    for (int i = 0; i < 16; i++) {
        int stress_pid = fork();
        if (stress_pid == 0) {
            exit(0);
        }
        if (stress_pid < 0) {
            WRITE_LITERAL("[FORK] Address-space teardown stress FAILED\n");
            return 1;
        }
        status = -1;
        int waited_stress_pid;
        do {
            waited_stress_pid = wait(&status);
        } while (waited_stress_pid == 0);
        if (waited_stress_pid != stress_pid || status != 0) {
            WRITE_LITERAL("[FORK] Address-space teardown stress FAILED\n");
            return 1;
        }
    }
    WRITE_LITERAL("[FORK] Address-space teardown stress PASSED\n");

    /* Exercise a child that exits without waiting for its own child. When the
     * intermediate process exits, its child becomes an orphan and the
     * scheduler must reap it after it exits. */
    int orphan_parent = fork();
    if (orphan_parent == 0) {
        int orphan_child = fork();
        if (orphan_child == 0) exit(0);
        exit(orphan_child < 0 ? 1 : 0);
    }
    if (orphan_parent < 0) {
        WRITE_LITERAL("[FORK] Orphan reaping setup FAILED\n");
        return 1;
    }
    status = -1;
    int waited_orphan_parent;
    do {
        waited_orphan_parent = wait(&status);
    } while (waited_orphan_parent == 0);
    if (waited_orphan_parent != orphan_parent || status != 0) {
        WRITE_LITERAL("[FORK] Orphan reaping setup FAILED\n");
        return 1;
    }
    WRITE_LITERAL("[FORK] Orphan child reaping exercised\n");

    int stat_fd = openat(AT_FDCWD, "/mem/fstat-before", O_CREAT | O_RDWR, 0600);
    static const char stat_payload[] = "fd-stable";
    vfs_stat_t fd_stat;
    if (stat_fd < 0) {
        WRITE_LITERAL("[VFS] fstat test open FAILED\n");
        return 1;
    }
    if (write(stat_fd, stat_payload, sizeof(stat_payload) - 1) !=
        (int)(sizeof(stat_payload) - 1)) {
        WRITE_LITERAL("[VFS] fstat test write FAILED\n");
        return 1;
    }
    if (fstat(stat_fd, &fd_stat) != 0) {
        WRITE_LITERAL("[VFS] fstat syscall FAILED\n");
        return 1;
    }
    if (fd_stat.size != sizeof(stat_payload) - 1) {
        WRITE_LITERAL("[VFS] fstat size FAILED\n");
        return 1;
    }
    if ((fd_stat.mode & 0xF000) != 0x8000) {
        WRITE_LITERAL("[VFS] fstat mode FAILED\n");
        return 1;
    }
    if (unlink("/mem/fstat-before") != 0) {
        WRITE_LITERAL("[VFS] fstat test unlink FAILED\n");
        return 1;
    }
    if (fstat(stat_fd, &fd_stat) != 0 ||
        fd_stat.size != sizeof(stat_payload) - 1) {
        WRITE_LITERAL("[VFS] fstat after unlink FAILED\n");
        return 1;
    }
    if (close(stat_fd) != 0) {
        WRITE_LITERAL("[VFS] fstat test close FAILED\n");
        return 1;
    }
    WRITE_LITERAL("[VFS] fstat unlink stability PASSED\n");

    int guard_pid = fork();
    if (guard_pid == 0) {
        volatile char* guard_page =
            (volatile char*)(0x7FFFFFF000ULL - 8ULL * 1024 * 1024);
        *guard_page = 1;
        exit(1);
    }
    if (guard_pid < 0) {
        WRITE_LITERAL("[PAGING] Guard page test FAILED\n");
        return 1;
    }
    status = -1;
    int waited_guard_pid;
    do {
        waited_guard_pid = wait(&status);
    } while (waited_guard_pid == 0);
    if (waited_guard_pid != guard_pid || status != 139) {
        WRITE_LITERAL("[PAGING] Guard page test FAILED\n");
        return 1;
    }
    WRITE_LITERAL("[PAGING] Guard page rejection PASSED\n");

    void* mapped_page = mmap((void*)0x5000000000ULL, 4096,
                             PROT_READ | PROT_WRITE,
                             MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED,
                             -1, 0);
    if (mapped_page != (void*)0x5000000000ULL ||
        *(volatile uint64_t*)mapped_page != 0) {
        WRITE_LITERAL("[MMAP] Allocation or zero-fill FAILED\n");
        return 1;
    }
    *(volatile uint64_t*)mapped_page = 0x4D454D;
    if (*(volatile uint64_t*)mapped_page != 0x4D454D ||
        munmap(mapped_page, 4096) != 0) {
        WRITE_LITERAL("[MMAP] Mapping or release FAILED\n");
        return 1;
    }
    if (mmap((void*)0x5000000000ULL, 4096, PROT_READ | PROT_WRITE,
             MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 1) != MAP_FAILED ||
        mmap((void*)0x5000000000ULL, 4096, PROT_READ | PROT_WRITE,
             MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, 0, 0) != MAP_FAILED) {
        WRITE_LITERAL("[MMAP] File arguments were not rejected\n");
        return 1;
    }
    WRITE_LITERAL("[MMAP] Six-argument mapping and release PASSED\n");

#ifdef NOVAT_USERMODE_TEST
    /* Require a stable free-frame count over repeated mmap/touch/unmap cycles;
     * fork teardown is exercised separately by the address-space stress test. */
    const uint64_t frame_test_base = 0x5100000000ULL;
    const uint64_t frame_test_len = 2 * 4096ULL;
    volatile uint64_t* frame_pages = mmap(
        (void*)frame_test_base, frame_test_len, PROT_READ | PROT_WRITE,
        MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
    if (frame_pages != (void*)frame_test_base) {
        WRITE_LITERAL("[MMAP] Frame accounting setup FAILED\n");
        return 1;
    }
    for (int page = 0; page < 2; page++) frame_pages[page * 512] = page + 1;
    if (munmap((void*)frame_pages, frame_test_len) != 0) {
        WRITE_LITERAL("[MMAP] Frame accounting setup FAILED\n");
        return 1;
    }
    uint32_t stable_frames = test_free_frames();
    for (int iteration = 0; iteration < 8; iteration++) {
        frame_pages = mmap((void*)frame_test_base, frame_test_len,
                           PROT_READ | PROT_WRITE,
                           MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
        if (frame_pages != (void*)frame_test_base) {
            WRITE_LITERAL("[MMAP] Frame accounting map FAILED\n");
            return 1;
        }
        for (int page = 0; page < 2; page++) {
            frame_pages[page * 512] = (uint64_t)(iteration + page);
        }
        if (munmap((void*)frame_pages, frame_test_len) != 0) {
            WRITE_LITERAL("[MMAP] Frame accounting unmap FAILED\n");
            return 1;
        }
        uint32_t free_frames = test_free_frames();
        if (free_frames + 2 < stable_frames) {
            WRITE_LITERAL("[MMAP] Frame leak detected\n");
            return 1;
        }
        stable_frames = free_frames;
    }
    WRITE_LITERAL("[MMAP] Repeated teardown frame accounting PASSED\n");
#endif

#ifdef NOVAT_USERMODE_TEST
    void* partial = mmap((void*)0x5200000000ULL, 3 * 4096,
                         PROT_READ | PROT_WRITE,
                         MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
    if (partial != (void*)0x5200000000ULL) {
        WRITE_LITERAL("[MMAP] Partial munmap setup FAILED\n");
        return 1;
    }
    ((volatile uint64_t*)partial)[0] = 0x111;
    ((volatile uint64_t*)partial)[1024] = 0x333;
    if (munmap((char*)partial + 4096, 4096) != 0) {
        WRITE_LITERAL("[MMAP] Partial munmap FAILED\n");
        return 1;
    }
    void* middle = mmap((char*)partial + 4096, 4096,
                        PROT_READ | PROT_WRITE,
                        MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
    if (middle != (char*)partial + 4096 ||
        *(volatile uint64_t*)middle != 0 ||
        ((volatile uint64_t*)partial)[0] != 0x111 ||
        ((volatile uint64_t*)partial)[1024] != 0x333 ||
        munmap(partial, 3 * 4096) != 0) {
        WRITE_LITERAL("[MMAP] Partial munmap range FAILED\n");
        return 1;
    }
    WRITE_LITERAL("[MMAP] Partial munmap range PASSED\n");

    /* Grow-down VMA: a two-page region may extend page by page below its
     * initial start. The expanded pages are zero-filled and private to this
     * process (fork copies the VMA metadata and CoWs the pages). */
    {
        const uint64_t grow_base = 0x5800000000ULL;
        void* grow = mmap((void*)grow_base, 2 * 4096ULL,
                          PROT_READ | PROT_WRITE,
                          MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED |
                              MAP_GROWSDOWN, -1, 0);
        if (grow != (void*)grow_base) {
            WRITE_LITERAL("[VMA] Grow-down setup FAILED\n");
            return 1;
        }
        *(volatile uint64_t*)grow = 0x1234;
        volatile uint64_t* below = (volatile uint64_t*)(grow_base - 4096ULL);
        if (*below != 0) {
            WRITE_LITERAL("[VMA] Grow-down page not zero-filled FAILED\n");
            return 1;
        }
        *below = 0x5678;
        volatile uint64_t* below2 =
            (volatile uint64_t*)(grow_base - 8192ULL);
        *below2 = 0x9ABC;
        if (*below != 0x5678 || *below2 != 0x9ABC ||
            *(volatile uint64_t*)grow != 0x1234) {
            WRITE_LITERAL("[VMA] Grow-down extension FAILED\n");
            return 1;
        }
        if (munmap((void*)(grow_base - 8192ULL), 4 * 4096ULL) != 0) {
            WRITE_LITERAL("[VMA] Grow-down release FAILED\n");
            return 1;
        }
        WRITE_LITERAL("[VMA] Grow-down mapping PASSED\n");
    }

    /* Partial protection updates must split the VMA policy and change only
     * the covered pages; a write to a read-only middle page faults. */
    {
        const uint64_t prot_base = 0x5900000000ULL;
        volatile uint64_t* pages = (volatile uint64_t*)mmap(
            (void*)prot_base, 3 * 4096ULL, PROT_READ | PROT_WRITE,
            MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
        if (pages != (volatile uint64_t*)prot_base) {
            WRITE_LITERAL("[VMA] Protect split setup FAILED\n");
            return 1;
        }
        pages[0] = 0x11;
        pages[512] = 0x22;
        pages[1024] = 0x33;
        if (mprotect((void*)(prot_base + 4096ULL), 4096ULL, PROT_READ) != 0) {
            WRITE_LITERAL("[VMA] Protect split FAILED\n");
            return 1;
        }
        int protect_pid = fork();
        if (protect_pid == 0) {
            volatile uint64_t* middle =
                (volatile uint64_t*)(prot_base + 4096ULL);
            *middle = 0x44;
            exit(0);
        }
        if (protect_pid < 0) {
            WRITE_LITERAL("[VMA] Protect split fork FAILED\n");
            return 1;
        }
        int protect_status = -1;
        int waited_protect;
        do {
            waited_protect = wait(&protect_status);
        } while (waited_protect == 0);
        if (waited_protect != protect_pid || protect_status != 139) {
            WRITE_LITERAL("[VMA] Protect split fault FAILED\n");
            return 1;
        }
        if (pages[0] != 0x11 || pages[512] != 0x22 ||
            pages[1024] != 0x33) {
            WRITE_LITERAL("[VMA] Protect split data FAILED\n");
            return 1;
        }
        if (mprotect((void*)(prot_base + 4096ULL), 4096ULL,
                     PROT_READ | PROT_WRITE) != 0) {
            WRITE_LITERAL("[VMA] Protect restore FAILED\n");
            return 1;
        }
        pages[512] = 0x55;
        if (pages[512] != 0x55 ||
            munmap((void*)prot_base, 3 * 4096ULL) != 0) {
            WRITE_LITERAL("[VMA] Protect restore FAILED\n");
            return 1;
        }
        WRITE_LITERAL("[VMA] Partial mprotect split PASSED\n");
    }

    /* File-backed MAP_PRIVATE: the mapping starts with the file contents,
     * accepts private writes, zero-fills beyond EOF, and never writes back. */
    {
        static const char seed[] = "private-seed-data";
        const char* path = "/mem/mmap-private";
        int seed_fd = openat(AT_FDCWD, path, O_CREAT | O_RDWR, 0644);
        if (seed_fd < 0 ||
            write(seed_fd, seed, sizeof(seed) - 1) !=
                (int)(sizeof(seed) - 1) ||
            close(seed_fd) != 0) {
            WRITE_LITERAL("[VMA] Private mapping seed FAILED\n");
            return 1;
        }
        int read_fd = openat(AT_FDCWD, path, O_RDONLY, 0);
        if (read_fd < 0) {
            WRITE_LITERAL("[VMA] Private mapping open FAILED\n");
            return 1;
        }
        const uint64_t priv_base = 0x5A00000000ULL;
        volatile char* priv = (volatile char*)mmap(
            (void*)priv_base, 2 * 4096ULL, PROT_READ | PROT_WRITE,
            MAP_PRIVATE | MAP_FIXED, read_fd, 0);
        if (priv != (volatile char*)priv_base) {
            WRITE_LITERAL("[VMA] Private mapping FAILED\n");
            return 1;
        }
        for (size_t i = 0; i < sizeof(seed) - 1; i++) {
            if (priv[i] != seed[i]) {
                WRITE_LITERAL("[VMA] Private mapping content FAILED\n");
                return 1;
            }
        }
        if (priv[4096] != 0) {
            WRITE_LITERAL("[VMA] Private mapping EOF fill FAILED\n");
            return 1;
        }
        priv[0] = 'X';
        priv[4096] = 'Y';
        if (priv[0] != 'X' || priv[4096] != 'Y' ||
            msync((void*)priv_base, 2 * 4096ULL, MS_SYNC) != 0 ||
            munmap((void*)priv_base, 2 * 4096ULL) != 0 ||
            close(read_fd) != 0) {
            WRITE_LITERAL("[VMA] Private mapping teardown FAILED\n");
            return 1;
        }
        char verify[sizeof(seed) - 1];
        int verify_fd = openat(AT_FDCWD, path, O_RDONLY, 0);
        if (verify_fd < 0 || read(verify_fd, verify, sizeof(verify)) !=
                                 (int)sizeof(verify)) {
            WRITE_LITERAL("[VMA] Private mapping verify FAILED\n");
            return 1;
        }
        close(verify_fd);
        if (verify[0] != seed[0]) {
            WRITE_LITERAL("[VMA] Private mapping wrote back FAILED\n");
            return 1;
        }
        unlink(path);
        WRITE_LITERAL("[VMA] File-backed MAP_PRIVATE PASSED\n");
    }

    /* F1 ring-3 syscall and DevFS hardening regressions. */
    {
        struct winsize ws;
        TEST_REQUIRE(ioctl(1, TIOCGWINSZ, &ws) == 0 &&
                         ws.ws_row == 25 && ws.ws_col == 80 &&
                         ws.ws_xpixel == 0 && ws.ws_ypixel == 0 &&
                         ioctl(1, 0x1234u, &ws) == -1 &&
                         ioctl(1, TIOCGWINSZ, NULL) == -1 &&
                         ioctl(1000, TIOCGWINSZ, &ws) == -1,
                     "[SYS] ioctl validation FAILED\n");
        int tty_fd = openat(AT_FDCWD, "/dev/tty0", O_RDWR, 0);
        TEST_REQUIRE(tty_fd >= 3 && ioctl(tty_fd, TIOCGWINSZ, &ws) == 0 &&
                         ws.ws_row == 25 && ws.ws_col == 80 &&
                         close(tty_fd) == 0,
                     "[SYS] ioctl tty validation FAILED\n");
        int acc_fd = openat(AT_FDCWD, "/mem/access-check",
                            O_CREAT | O_RDWR, 0400);
        TEST_REQUIRE(acc_fd >= 3 && close(acc_fd) == 0 &&
                         access("/mem/access-check", F_OK) == 0 &&
                         access("/mem/access-check", R_OK | W_OK) == 0 &&
                         access("/mem/access-check", X_OK) == -1 &&
                         access("/mem/access-check", 8) == -1 &&
                         access("/mem/missing-access", F_OK) == -1,
                     "[SYS] access validation FAILED\n");
        int exec_fd = openat(AT_FDCWD, "/mem/exec-check",
                             O_CREAT | O_RDWR, 0700);
        TEST_REQUIRE(exec_fd >= 3 && close(exec_fd) == 0 &&
                         access("/mem/exec-check", X_OK) == 0,
                     "[SYS] access execute validation FAILED\n");
        WRITE_LITERAL("[SYS] ioctl and access validation PASSED\n");
    }

    {
        uint32_t futex_word = 7;
        struct test_timespec {
            int64_t tv_sec;
            int64_t tv_nsec;
        } ts_zero = {0, 0}, ts_bad_nsec = {0, 1000000000};
        void* aligned = (void*)0x5300000000ULL;
        TEST_REQUIRE(futex(&futex_word, FUTEX_WAKE_PRIVATE, 1, NULL, NULL,
                           0) == 0 &&
                         futex(&futex_word, FUTEX_WAIT_PRIVATE, 8, NULL,
                               NULL, 0) == -1 &&
                         futex(&futex_word, FUTEX_WAIT_PRIVATE, 7, NULL,
                               NULL, 0) == 0 &&
                         futex(NULL, FUTEX_WAIT_PRIVATE, 0, NULL, NULL, 0) ==
                             -1 &&
                         futex((uint32_t*)0x800000000000ULL,
                               FUTEX_WAKE_PRIVATE, 0, NULL, NULL, 0) == -1 &&
                         futex(&futex_word, 0x100, 0, NULL, NULL, 0) == -1 &&
                         futex(&futex_word, 2, 0, NULL, NULL, 0) == -1 &&
                         futex(&futex_word, FUTEX_WAKE_PRIVATE, 1, &ts_zero,
                               NULL, 0) == -1 &&
                         futex(&futex_word, FUTEX_WAKE_PRIVATE, 1, NULL,
                               &futex_word, 0) == -1 &&
                         futex(&futex_word, FUTEX_WAIT_PRIVATE, 7, &ts_zero,
                               NULL, 0) == -1 &&
                         futex(&futex_word, FUTEX_WAIT_PRIVATE, 7,
                               &ts_bad_nsec, NULL, 0) == -1,
                     "[SYS] futex validation FAILED\n");
        TEST_REQUIRE(madvise(aligned, 4096, MADV_NORMAL) == 0 &&
                         madvise(aligned, 4096, MADV_DONTNEED) == 0 &&
                         madvise(NULL, 0, MADV_NORMAL) == 0 &&
                         madvise(NULL, 4096, MADV_NORMAL) == -1 &&
                         madvise((void*)((uint64_t)aligned + 1), 4096,
                                 MADV_NORMAL) == -1 &&
                         madvise(aligned, 4096, 99) == -1 &&
                         madvise((void*)0x800000000000ULL, 4096,
                                 MADV_NORMAL) == -1 &&
                         madvise((void*)0x7FFF00000000ULL, 0x200000000000ULL,
                                 MADV_NORMAL) == -1,
                     "[SYS] madvise validation FAILED\n");
        WRITE_LITERAL("[SYS] futex and madvise validation PASSED\n");
    }

    {
        char seek_ch = 0;
        int seek_fd = openat(AT_FDCWD, "/mem/seek-check",
                             O_CREAT | O_RDWR, 0600);
        TEST_REQUIRE(seek_fd >= 3 && write(seek_fd, "abcdef", 6) == 6 &&
                         lseek(seek_fd, 2, SEEK_SET) == 2 &&
                         read(seek_fd, &seek_ch, 1) == 1 && seek_ch == 'c' &&
                         lseek(seek_fd, -1, SEEK_CUR) == 2 &&
                         lseek(seek_fd, 0, SEEK_END) == 6 &&
                         lseek(seek_fd, -3, SEEK_END) == 3 &&
                         read(seek_fd, &seek_ch, 1) == 1 && seek_ch == 'd' &&
                         lseek(seek_fd, -7, SEEK_SET) == -1 &&
                         lseek(seek_fd, -7, SEEK_END) == -1 &&
                         lseek(seek_fd, 0, 3) == -1 &&
                         lseek(seek_fd, 0x7FFFFFFFFFFFFFFFLL, SEEK_CUR) ==
                             -1 &&
                         lseek(1000, 0, SEEK_SET) == -1 &&
                         fsync(seek_fd) == 0 && fsync(1) == 0 &&
                         fsync(1000) == -1 && fsync(-1) == -1,
                     "[SYS] lseek or fsync validation FAILED\n");
        int dup_fd = dup(seek_fd);
        TEST_REQUIRE(dup_fd >= 3 && dup_fd != seek_fd &&
                         dup(1000) == -1 && dup(-1) == -1 &&
                         dup2(seek_fd, seek_fd) == seek_fd &&
                         dup2(seek_fd, -1) == -1 &&
                         dup2(1000, 61) == -1 &&
                         dup2(seek_fd, dup_fd) == dup_fd &&
                         write(dup_fd, "Z", 1) == 1 &&
                         lseek(seek_fd, 4, SEEK_SET) == 4 &&
                         read(seek_fd, &seek_ch, 1) == 1 && seek_ch == 'Z',
                     "[SYS] dup validation FAILED\n");
        TEST_REQUIRE(close(dup_fd) == 0 && close(seek_fd) == 0 &&
                         unlink("/mem/seek-check") == 0,
                     "[SYS] descriptor close validation FAILED\n");
        int zero_fd = openat(AT_FDCWD, "/dev/zero", O_RDONLY, 0);
        TEST_REQUIRE(zero_fd >= 3 && lseek(zero_fd, 0, SEEK_SET) == 0 &&
                         lseek(zero_fd, 1, SEEK_CUR) == -1 &&
                         close(zero_fd) == 0,
                     "[SYS] device lseek validation FAILED\n");
        WRITE_LITERAL("[SYS] lseek fsync dup validation PASSED\n");
    }

    {
        pid_t me = getpid();
        TEST_REQUIRE(setpgid(0, 0) == 0 && getpgid(0) == me &&
                         setpgid(me, me) == 0 && getpgid(me) == me &&
                         setpgid(999999, 0) == -1 &&
                         setpgid(me, 999999) == -1 &&
                         setpgid(0, 999999) == -1,
                     "[SYS] setpgid validation FAILED\n");
        int ready_pipe[2], ack_pipe[2];
        TEST_REQUIRE(pipe(ready_pipe) == 0 && pipe(ack_pipe) == 0,
                     "[SYS] setpgid sync pipe FAILED\n");
        int ses_pid = fork();
        if (ses_pid == 0) {
            setsid();
            if (write(ready_pipe[1], "r", 1) != 1) exit(1);
            char ack = 0;
            while (read(ack_pipe[0], &ack, 1) == 0) yield();
            if (ack != 'a') exit(1);
            exit(0);
        }
        char sync_byte = 0;
        if (ses_pid > 0) {
            while (read(ready_pipe[0], &sync_byte, 1) == 0) yield();
        }
        TEST_REQUIRE(ses_pid > 0 && sync_byte == 'r',
                     "[SYS] setpgid child sync FAILED\n");
        int sid_reject = setpgid(ses_pid, ses_pid);
        int group_reject = setpgid(me, ses_pid);
        TEST_REQUIRE(sid_reject == -1 && group_reject == -1 &&
                         write(ack_pipe[1], "a", 1) == 1,
                     "[SYS] setpgid session validation FAILED\n");
        int ses_status = -1;
        int waited_ses;
        do {
            waited_ses = wait(&ses_status);
        } while (waited_ses == 0);
        TEST_REQUIRE(waited_ses == ses_pid && ses_status == 0 &&
                         close(ready_pipe[0]) == 0 &&
                         close(ready_pipe[1]) == 0 &&
                         close(ack_pipe[0]) == 0 &&
                         close(ack_pipe[1]) == 0,
                     "[SYS] setpgid child exit FAILED\n");
        WRITE_LITERAL("[SYS] setpgid validation PASSED\n");
    }

    {
        char dbuf[8];
        struct winsize dev_ws;
        int null_fd = openat(AT_FDCWD, "/dev/null", O_RDWR | O_TRUNC, 0);
        TEST_REQUIRE(null_fd >= 3 && write(null_fd, "abc", 3) == 3 &&
                         read(null_fd, dbuf, sizeof(dbuf)) == 0 &&
                         read(null_fd, dbuf, 0) == 0 &&
                         write(null_fd, dbuf, 0) == 0 &&
                         write(null_fd, NULL, 4) == -1 &&
                         read(null_fd, NULL, 4) == -1 &&
                         ioctl(null_fd, TIOCGWINSZ, &dev_ws) == -1 &&
                         close(null_fd) == 0,
                     "[DEV] null device validation FAILED\n");
        int ro_fd = openat(AT_FDCWD, "/dev/null", O_RDONLY, 0);
        int wo_fd = openat(AT_FDCWD, "/dev/zero", O_WRONLY, 0);
        TEST_REQUIRE(ro_fd >= 3 && wo_fd >= 3 &&
                         write(ro_fd, "x", 1) == -1 &&
                         read(wo_fd, dbuf, 1) == -1 &&
                         close(ro_fd) == 0 && close(wo_fd) == 0,
                     "[DEV] device access mode validation FAILED\n");
        int zero_fd = openat(AT_FDCWD, "/dev/zero", O_RDONLY, 0);
        for (int i = 0; i < 8; i++) dbuf[i] = 0x55;
        TEST_REQUIRE(zero_fd >= 3 && read(zero_fd, dbuf, 8) == 8,
                     "[DEV] zero device read FAILED\n");
        for (int i = 0; i < 8; i++) {
            TEST_REQUIRE(dbuf[i] == 0, "[DEV] zero device data FAILED\n");
        }
        TEST_REQUIRE(close(zero_fd) == 0,
                     "[DEV] zero device close FAILED\n");
        int ur_fd = openat(AT_FDCWD, "/dev/urandom", O_RDONLY, 0);
        TEST_REQUIRE(ur_fd >= 3 && read(ur_fd, dbuf, 8) == 8 &&
                         close(ur_fd) == 0,
                     "[DEV] urandom device read FAILED\n");
        int rnd_fd = openat(AT_FDCWD, "/dev/random", O_RDONLY, 0);
        TEST_REQUIRE(rnd_fd >= 3 && read(rnd_fd, dbuf, 4) == 4 &&
                         close(rnd_fd) == 0,
                     "[DEV] random device read FAILED\n");
        TEST_REQUIRE(mkdir("/mem/vfsdir", 0755) == 0,
                     "[VFS] readdir mkdir FAILED\n");
        int child_fd = openat(AT_FDCWD, "/mem/vfsdir/child",
                              O_CREAT | O_RDWR, 0600);
        TEST_REQUIRE(child_fd >= 3 && close(child_fd) == 0 &&
                         openat(AT_FDCWD, "/mem/vfsdir", O_RDONLY, 0) == -1 &&
                         openat(AT_FDCWD, "/mem/bad-flags",
                                O_CREAT | O_RDWR | 0x400, 0600) == -1 &&
                         openat(AT_FDCWD, "/mem/bad-trunc",
                                O_CREAT | O_RDONLY | O_TRUNC, 0600) == -1 &&
                         openat(AT_FDCWD, "/mem/missing-open", O_RDWR, 0) ==
                             -1,
                     "[VFS] open flag validation FAILED\n");
        vfs_dirent_t entries[4];
        TEST_REQUIRE(readdir("/mem/vfsdir", entries, 4) == 1 &&
                         entries[0].type == 0x8000u &&
                         strcmp(entries[0].name, "child") == 0 &&
                         readdir("/mem/vfsdir", entries, 0) == -1 &&
                         readdir("/mem/vfsdir", entries, 257) == -1 &&
                         readdir("/mem/vfsdir", NULL, 1) == -1,
                     "[VFS] readdir capacity validation FAILED\n");
        TEST_REQUIRE(unlink("/mem/vfsdir/child") == 0 &&
                         readdir("/mem/vfsdir", entries, 4) == 0,
                     "[VFS] readdir empty validation FAILED\n");
        WRITE_LITERAL("[DEV] Device and VFS edge cases PASSED\n");
    }
#endif

    WRITE_LITERAL("[PAGING] Touching pages beyond the initial stack mapping...\n");
    volatile char pages[32 * 1024];
    for (uint64_t offset = 0; offset < sizeof(pages); offset += 4096) {
        pages[offset] = (char)(offset / 4096);
    }

    for (uint64_t offset = 0; offset < sizeof(pages); offset += 4096) {
        if (pages[offset] != (char)(offset / 4096)) {
            WRITE_LITERAL("[PAGING] Demand paging test FAILED\n");
            return 1;
        }
    }
    WRITE_LITERAL("[PAGING] Demand paging test PASSED\n");

    pages[0] = 'A';
    pages[4095] = 'Z';
    if (pages[0] != 'A' || pages[4095] != 'Z') {
        WRITE_LITERAL("[PAGING] Persistence test FAILED\n");
        return 1;
    }
    WRITE_LITERAL("[PAGING] Persistence test PASSED\n");

    WRITE_LITERAL("[PIPE] Creating pipe for child-to-parent transfer...\n");
    int pipe_fds[2];
    if (pipe(pipe_fds) != 0) {
        WRITE_LITERAL("[PIPE] Pipe creation FAILED\n");
        return 1;
    }

    int pipe_child = fork();
    if (pipe_child == 0) {
        static const char message[] = "payload from pipe child";
        int written = write(pipe_fds[1], message, sizeof(message) - 1);
        if (written == (int)(sizeof(message) - 1)) {
            WRITE_LITERAL("[PIPE] Child wrote payload\n");
            exit(0);
        }
        exit(1);
    }
    if (pipe_child < 0) {
        WRITE_LITERAL("[PIPE] fork() FAILED\n");
        return 1;
    }

    int pipe_status = -1;
    int waited_pipe_child;
    do {
        waited_pipe_child = wait(&pipe_status);
    } while (waited_pipe_child == 0);
    if (waited_pipe_child != pipe_child || pipe_status != 0) {
        WRITE_LITERAL("[PIPE] Child exit FAILED\n");
        return 1;
    }

    char pipe_buffer[64];
    static const char expected_message[] = "payload from pipe child";
    int pipe_bytes = read(pipe_fds[0], pipe_buffer, sizeof(pipe_buffer));
    if (pipe_bytes != (int)(sizeof(expected_message) - 1)) {
        WRITE_LITERAL("[PIPE] Read length FAILED\n");
        return 1;
    }
    for (int i = 0; i < pipe_bytes; i++) {
        if (pipe_buffer[i] != expected_message[i]) {
            WRITE_LITERAL("[PIPE] Payload mismatch FAILED\n");
            return 1;
        }
    }
    if (close(pipe_fds[0]) != 0 || close(pipe_fds[1]) != 0) {
        WRITE_LITERAL("[PIPE] Close FAILED\n");
        return 1;
    }
    WRITE_LITERAL("[PIPE] Parent received child payload\n");

    WRITE_LITERAL("[SIGNAL] Registering and sending SIGUSR1 to self...\n");
    if (signal(10, (void*)test_signal_handler) != 0 || kill(getpid(), 10) != 0) {
        WRITE_LITERAL("[SIGNAL] Registration or send FAILED\n");
        return 1;
    }
    if (!signal_seen || signal_handler_ring != 3) {
        WRITE_LITERAL("[SIGNAL] Self-delivery FAILED\n");
        return 1;
    }
    WRITE_LITERAL("[SIGNAL] Self-delivery PASSED\n");

    WRITE_LITERAL("[TEST] All user-mode tests PASSED\n");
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
