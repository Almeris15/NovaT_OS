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
