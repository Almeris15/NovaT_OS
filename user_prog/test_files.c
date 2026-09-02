/*
 * test_files.c - Test file operations and device files
 * Tests: file I/O, device files, stat, directory operations
 */

#include "libc/libc.h"

int main(int argc, char* argv[]) {
    write(1, "=== File Operations and Device Test ===\n", 42);
    
    /* Test 1: Write to /dev/null */
    write(1, "\n[Test 1] Testing /dev/null...\n", 33);
    int fd_null = open("/dev/null");
    if (fd_null >= 0) {
        write(1, "Opened /dev/null\n", 18);
        const char* msg = "This goes to /dev/null";
        write(fd_null, msg, strlen(msg));
        close(fd_null);
        write(1, "Successfully wrote to /dev/null\n", 33);
    } else {
        write(1, "Failed to open /dev/null\n", 26);
    }
    
    /* Test 2: Read from /dev/zero */
    write(1, "\n[Test 2] Testing /dev/zero...\n", 33);
    int fd_zero = open("/dev/zero");
    if (fd_zero >= 0) {
        write(1, "Opened /dev/zero\n", 18);
        unsigned char buf[8];
        int nread = read(fd_zero, buf, 8);
        printf("Read %d bytes from /dev/zero: ", nread);
        for (int i = 0; i < nread; i++) {
            printf("%02x ", buf[i]);
        }
        write(1, "\n", 1);
        close(fd_zero);
    } else {
        write(1, "Failed to open /dev/zero\n", 26);
    }
    
    /* Test 3: Read from /dev/random */
    write(1, "\n[Test 3] Testing /dev/random...\n", 34);
    int fd_rand = open("/dev/random");
    if (fd_rand >= 0) {
        write(1, "Opened /dev/random\n", 19);
        unsigned char rbuf[16];
        int rlen = read(fd_rand, rbuf, 16);
        printf("Read %d random bytes: ", rlen);
        for (int i = 0; i < rlen; i++) {
            printf("%02x ", rbuf[i]);
        }
        write(1, "\n", 1);
        close(fd_rand);
    } else {
        write(1, "Failed to open /dev/random\n", 28);
    }
    
    /* Test 4: Console output (stdout) */
    write(1, "\n[Test 4] Testing console output...\n", 37);
    write(1, "This is written directly to stdout\n", 35);
    printf("Using printf: Counter = %d\n", 42);
    
    /* Test 5: Memory filesystem */
    write(1, "\n[Test 5] Testing memory filesystem...\n", 40);
    write(1, "Attempting to access /mem directory...\n", 40);
    int fd_mem = open("/mem");
    if (fd_mem >= 0) {
        write(1, "Successfully opened /mem\n", 26);
        close(fd_mem);
    } else {
        write(1, "/mem not accessible (may not exist yet)\n", 41);
    }
    
    /* Test 6: Root directory */
    write(1, "\n[Test 6] Testing root directory access...\n", 44);
    int fd_root = open("/");
    if (fd_root >= 0) {
        write(1, "Successfully opened /\n", 23);
        close(fd_root);
    } else {
        write(1, "Failed to open /\n", 18);
    }
    
    write(1, "\n=== File Test Complete ===\n", 29);
    return 0;
}