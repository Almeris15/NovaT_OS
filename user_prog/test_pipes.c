/*
 * test_pipes.c - Test pipe functionality
 * Tests: pipe creation, inter-process communication, data passing
 */

#include "libc/libc.h"

int main(int argc, char* argv[]) {
    write(1, "=== Pipe Functionality Test ===\n", 33);
    
    /* Test 1: Create a pipe */
    write(1, "\n[Test 1] Creating pipe...\n", 28);
    int pipefd[2];
    int rc = pipe(pipefd);
    printf("pipe() returned: %d\n", rc);
    if (rc != 0) {
        write(1, "ERROR: pipe creation failed\n", 29);
        exit(1);
    }
    printf("Pipe FDs: read=%d, write=%d\n", pipefd[0], pipefd[1]);
    
    /* Test 2: Write to pipe and read from it (same process) */
    write(1, "\n[Test 2] Write to pipe and read (same process)...\n", 53);
    const char* test_msg = "Hello from pipe!";
    int len = strlen(test_msg);
    int wrote = write(pipefd[1], test_msg, len);
    printf("Wrote %d bytes to pipe\n", wrote);
    
    char buf[64];
    int nread = read(pipefd[0], buf, 64);
    printf("Read %d bytes from pipe\n", nread);
    if (nread > 0) {
        buf[nread] = '\0';
        printf("Data: %s\n", buf);
    }
    
    /* Test 3: Fork and test IPC */
    write(1, "\n[Test 3] Testing IPC with fork...\n", 36);
    
    int pipefd2[2];
    rc = pipe(pipefd2);
    if (rc != 0) {
        write(1, "ERROR: pipe2 creation failed\n", 30);
        exit(1);
    }
    
    int child_pid = fork();
    if (child_pid == 0) {
        /* Child process */
        write(1, "Child: sending message to parent\n", 34);
        const char* child_msg = "Message from child";
        write(pipefd2[1], child_msg, strlen(child_msg));
        exit(0);
    } else if (child_pid > 0) {
        /* Parent process */
        printf("Parent: forked child PID=%d\n", child_pid);
        
        char rbuf[64];
        int rlen = read(pipefd2[0], rbuf, 64);
        if (rlen > 0) {
            rbuf[rlen] = '\0';
            printf("Parent received: %s\n", rbuf);
        }
        
        int status = 0;
        wait(&status);
        write(1, "Parent: child exited\n", 22);
    } else {
        write(1, "ERROR: fork failed\n", 19);
        exit(1);
    }
    
    write(1, "\n=== Pipe Test Complete ===\n", 29);
    return 0;
}