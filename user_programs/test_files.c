/*
 * test_files.c - Test file operations and device files
 * Tests: file I/O, device files, stat, directory operations
 */

#include "../kernel/libc.h"

/* File descriptor numbers */
#define STDIN  0
#define STDOUT 1
#define STDERR 2

/* Syscall numbers */
#define SYS_OPEN 2
#define SYS_CLOSE 3
#define SYS_READ 0
#define SYS_WRITE 1
#define SYS_STAT 4

int open_syscall(const char* path, int flags) {
    return syscall(SYS_OPEN, path, flags);
}

int close_syscall(int fd) {
    return syscall(SYS_CLOSE, fd);
}

int stat_syscall(const char* path, void* statbuf) {
    return syscall(SYS_STAT, path, statbuf);
}

int main(int argc, char* argv[]) {
    write(1, "=== File Operations and Device Test ===\n", 41);
    
    /* Test 1: Write to /dev/null */
    write(1, "\n[Test 1] Testing /dev/null...\n", 32);
    int fd_null = open_syscall("/dev/null", 1);  /* flags=1 for write */
    if (fd_null >= 0) {
        write(1, "Opened /dev/null\n", 17);
        const char* msg = "This goes to /dev/null";
        write(fd_null, msg, strlen(msg));
        close_syscall(fd_null);
        write(1, "Successfully wrote to /dev/null\n", 32);
    } else {
        write(1, "Failed to open /dev/null\n", 25);
    }
    
    /* Test 2: Read from /dev/zero */
    write(1, "\n[Test 2] Testing /dev/zero...\n", 32);
    int fd_zero = open_syscall("/dev/zero", 0);  /* flags=0 for read */
    if (fd_zero >= 0) {
        write(1, "Opened /dev/zero\n", 17);
        unsigned char buf[8];
        int nread = read(fd_zero, buf, 8);
        printf("Read %d bytes from /dev/zero: ", nread);
        for (int i = 0; i < nread; i++) {
            printf("%02x ", buf[i]);
        }
        write(1, "\n", 1);
        close_syscall(fd_zero);
    } else {
        write(1, "Failed to open /dev/zero\n", 25);
    }
    
    /* Test 3: Read from /dev/random */
    write(1, "\n[Test 3] Testing /dev/random...\n", 33);
    int fd_rand = open_syscall("/dev/random", 0);
    if (fd_rand >= 0) {
        write(1, "Opened /dev/random\n", 19);
        unsigned char rbuf[16];
        int rlen = read(fd_rand, rbuf, 16);
        printf("Read %d random bytes: ", rlen);
        for (int i = 0; i < rlen; i++) {
            printf("%02x ", rbuf[i]);
        }
        write(1, "\n", 1);
        close_syscall(fd_rand);
    } else {
        write(1, "Failed to open /dev/random\n", 27);
    }
    
    /* Test 4: Console output (stdout) */
    write(1, "\n[Test 4] Testing console output...\n", 36);
    write(1, "This is written directly to stdout\n", 34);
    printf("Using printf: Counter = %d\n", 42);
    
    /* Test 5: Memory filesystem */
    write(1, "\n[Test 5] Testing memory filesystem...\n", 39);
    
    /* Try to list /mem */
    write(1, "Attempting to access /mem directory...\n", 39);
    int fd_mem = open_syscall("/mem", 0);
    if (fd_mem >= 0) {
        write(1, "Successfully opened /mem\n", 25);
        close_syscall(fd_mem);
    } else {
        write(1, "/mem not accessible (may not exist yet)\n", 40);
    }
    
    /* Test 6: Root directory */
    write(1, "\n[Test 6] Testing root directory access...\n", 43);
    int fd_root = open_syscall("/", 0);
    if (fd_root >= 0) {
        write(1, "Successfully opened /\n", 22);
        close_syscall(fd_root);
    } else {
        write(1, "Failed to open /\n", 17);
    }
    
    write(1, "\n=== File Test Complete ===\n", 28);
    return 0;
}
