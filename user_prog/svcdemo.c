/* Long-running service used by the F2 service-manager gate.
 *
 * It prints its arguments once and then yields forever so the shell can list,
 * stop, restart, and inspect the captured log under /persist/log/ (the gate
 * configures service `svc`, producing /persist/log/svc.log). */

#include "libc/libc.h"

int main(int argc, char** argv) {
    printf("[svcdemo] started");
    for (int i = 1; i < argc; i++) printf(" %s", argv[i]);
    printf("\n");
    for (;;) {
        yield();
    }
    return 0;
}
