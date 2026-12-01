/*
 * u0test.c - Deterministic packaged-user launch check (roadmap U0).
 *
 * The shell launches this program from the read-only /bin archive embedded in
 * the kernel image:
 *
 *     exec /bin/u0test alpha beta
 *
 * It verifies that the kernel forwards argc/argv and the shell environment to
 * a standalone ELF and prints stable markers consumed by `make u0-test` /
 * `make test`. The same binary is also launched by bare name (`exec u0test
 * alpha beta bare`) so the gate covers PATH resolution.
 */

#include "libc/libc.h"

int main(int argc, char* argv[], char* envp[]) {
    __libc_init_env(envp);

    write(1, "[U0] packaged argv/env launch\n",
          sizeof("[U0] packaged argv/env launch\n") - 1);

    int ok = 1;
    if (argc >= 3 && argv && strcmp(argv[1], "alpha") == 0 &&
        strcmp(argv[2], "beta") == 0) {
        write(1, "[U0] argv alpha beta PASSED\n",
              sizeof("[U0] argv alpha beta PASSED\n") - 1);
    } else {
        write(1, "[U0] argv FAILED\n", sizeof("[U0] argv FAILED\n") - 1);
        ok = 0;
    }

    const char* path = getenv("PATH");
    if (path && strcmp(path, "/bin") == 0) {
        write(1, "[U0] env PATH=/bin PASSED\n",
              sizeof("[U0] env PATH=/bin PASSED\n") - 1);
    } else {
        write(1, "[U0] env PATH FAILED\n", sizeof("[U0] env PATH FAILED\n") - 1);
        ok = 0;
    }

    const char* user = getenv("USER");
    if (user && strcmp(user, "root") == 0) {
        write(1, "[U0] env USER=root PASSED\n",
              sizeof("[U0] env USER=root PASSED\n") - 1);
    } else {
        write(1, "[U0] env USER FAILED\n", sizeof("[U0] env USER FAILED\n") - 1);
        ok = 0;
    }

    /* The gate also launches this binary by bare name (`exec u0test ...`) to
     * prove PATH resolution. Reaching this point at all is the proof; the
     * extra argument only marks that launch so the gate can require it. */
    if (argc >= 4 && argv && strcmp(argv[3], "bare") == 0) {
        write(1, "[U0] bare-name PATH resolution PASSED\n",
              sizeof("[U0] bare-name PATH resolution PASSED\n") - 1);
    }

    if (ok) {
        write(1, "[U0] PASS\n", sizeof("[U0] PASS\n") - 1);
    } else {
        write(1, "[U0] FAIL\n", sizeof("[U0] FAIL\n") - 1);
    }
    return ok ? 0 : 1;
}

/* The kernel places argc/argv/envp on the initial user stack. Pass them to
 * main and terminate through SYS_EXIT instead of returning into no man's land. */
__attribute__((naked, used)) void _start(void) {
    __asm__ __volatile__(
        "xorl %ebp, %ebp\n\t"
        "movq (%rsp), %rdi\n\t"
        "leaq 8(%rsp), %rsi\n\t"
        "leaq 8(%rsi,%rdi,8), %rdx\n\t"
        "andq $-16, %rsp\n\t"
        "call main\n\t"
        "movl %eax, %edi\n\t"
        "xorl %eax, %eax\n\t"
        "syscall\n\t"
        "1: jmp 1b\n\t");
}
