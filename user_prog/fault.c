/* fault.c - Deliberate invalid user access used by the U2/G16 recovery gate.
 *
 * The shell launches this image through `exec`; the resulting page fault must
 * terminate the user image and return to the kernel shell instead of halting
 * the machine or leaving the sole task in TASK_EXITING.
 */

#include "libc/libc.h"

int main(void) {
    printf("[fault] dereferencing unmapped user address\n");
    volatile uint64_t value = *(volatile uint64_t*)0x0000700000000000ULL;
    printf("[fault] unexpected survival: %lu\n", (unsigned long)value);
    return 1;
}
