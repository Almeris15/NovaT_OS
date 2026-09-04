#include "libc/libc.h"

int main() {
    printf("Testing mmap/munmap...\n");

    /* Test 1: Anonymous mmap */
    void* addr = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_ANONYMOUS | MAP_PRIVATE, -1, 0);
    if (addr == MAP_FAILED) {
        printf("FAIL: mmap returned MAP_FAILED\n");
        exit(1);
    }
    printf("mmap allocated at %p\n", addr);

    /* Write to the mapped memory */
    int* p = (int*)addr;
    *p = 42;
    printf("Wrote 42 to mapped memory, read back: %d\n", *p);

    /* Test 2: munmap */
    if (munmap(addr, 4096) != 0) {
        printf("FAIL: munmap failed\n");
        exit(1);
    }
    printf("munmap succeeded\n");

    /* Test 3: Multiple pages */
    addr = mmap(NULL, 16384, PROT_READ | PROT_WRITE, MAP_ANONYMOUS | MAP_PRIVATE, -1, 0);
    if (addr == MAP_FAILED) {
        printf("FAIL: large mmap failed\n");
        exit(1);
    }
    printf("Large mmap (16KB) at %p\n", addr);

    int* arr = (int*)addr;
    for (int i = 0; i < 4096; i++) {
        arr[i] = i;
    }
    printf("Wrote 4096 integers\n");

    if (munmap(addr, 16384) != 0) {
        printf("FAIL: large munmap failed\n");
        exit(1);
    }
    printf("Large munmap succeeded\n");

    printf("All mmap tests PASSED!\n");
    exit(0);
}