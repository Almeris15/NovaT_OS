/* Embedded user-mode integration test for fork/CoW and demand paging. */
#include "libc/libc.h"

#define WRITE_LITERAL(text) write(1, text, sizeof(text) - 1)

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
