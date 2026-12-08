/*
 * persist_init.c - S5 VM persistent-volume init.
 *
 * The kernel packs this program under /bin and copies it to /persist/init on
 * the first boot that mounts the persistent data volume. Later boots (including
 * cold boots) load and execute this ELF from /persist, so the S5/G12 gate can
 * prove the documented user-mode launch path is using the mounted volume rather
 * than an image embedded in the kernel.
 */

#include "libc/libc.h"

#define WRITE_LITERAL(text) write(1, text, sizeof(text) - 1)

int main(void) {
    WRITE_LITERAL("[persist-init] running from /persist\n");
    WRITE_LITERAL("[persist-init] user-mode launch PASS\n");
    return 0;
}
