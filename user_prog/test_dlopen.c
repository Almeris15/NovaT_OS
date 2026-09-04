/*
 * Dynamic linking test program
 * Tests dlopen, dlsym, dlclose
 */

#include "libc/libc.h"

/* Function type for shared library */
typedef int (*add_func_t)(int, int);

int main(int argc, char** argv) {
    (void)argc;
    (void)argv;
    
    printf("Testing dynamic linking...\n");
    
    /* Test 1: dlopen */
    void* handle = dlopen("libtest.so", 0);
    if (!handle) {
        printf("dlopen failed (expected - libtest.so doesn't exist yet)\n");
    } else {
        printf("dlopen succeeded: handle=%p\n", handle);
    }
    
    /* Test 2: dlsym on self (current executable) */
    void* sym = dlsym(handle, "printf");
    if (sym) {
        printf("dlsym found printf at %p\n", sym);
    } else {
        printf("dlsym failed to find printf\n");
    }
    
    /* Test 3: dlclose */
    if (handle) {
        int rc = dlclose(handle);
        printf("dlclose returned: %d\n", rc);
    }
    
    /* Test 4: mprotect */
    void* addr = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (addr != MAP_FAILED) {
        printf("mmap allocated at %p\n", addr);
        int rc = mprotect(addr, 4096, PROT_READ);
        printf("mprotect to PROT_READ: %d\n", rc);
        rc = mprotect(addr, 4096, PROT_READ | PROT_WRITE);
        printf("mprotect to PROT_READ|PROT_WRITE: %d\n", rc);
        munmap(addr, 4096);
    } else {
        printf("mmap failed\n");
    }
    
    printf("Dynamic linking test complete\n");
    exit(0);
}