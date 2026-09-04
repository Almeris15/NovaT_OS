/* musl smoke test for NovaT_OS.
 *
 * Build with musl sysroot (see user_prog/musl/README.md):
 *   $CC -static -nostdlib -Ttext=0x400000 -I musl/sysroot/include \
 *     musl/sysroot/lib/crt1.o hello_musl.c musl/sysroot/lib/libc.a \
 *     -o build/hello_musl
 *
 * Exercises the Phase-1 musl path: TLS setup (arch_prctl via crt),
 * brk/mmap malloc arena, write, uname, clock_gettime, exit_group.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/utsname.h>
#include <time.h>

int main(int argc, char **argv)
{
    printf("hello, musl on NovaT_OS (argc=%d)\n", argc);
    for (int i = 0; i < argc; i++)
        printf("argv[%d]=%s\n", i, argv[i] ? argv[i] : "(null)");

    /* malloc arena -> brk/mmap */
    char *p = malloc(64);
    if (!p) {
        printf("FAIL: malloc\n");
        return 1;
    }
    strcpy(p, "musl heap ok");
    printf("%s\n", p);
    free(p);

    struct utsname u;
    if (uname(&u) == 0)
        printf("uname: %s %s %s %s\n", u.sysname, u.nodename, u.release, u.machine);
    else
        printf("uname: unavailable\n");

    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) == 0)
        printf("ticks: %ld.%09ld\n", (long)ts.tv_sec, (long)ts.tv_nsec);

    printf("PASS\n");
    return 0;
}
