/*
 * test_fork.c - Test fork() and copy-on-write
 * Tests: process creation, memory independence, parent-child relationship
 */

#include "libc/libc.h"

int main(int argc, char* argv[]) {
    write(1, "=== Fork and Copy-on-Write Test ===\n", 37);
    
    int parent_pid = getpid();
    printf("Parent PID: %d\n", parent_pid);
    
    /* Test 1: Basic fork */
    write(1, "\n[Test 1] Creating child process...\n", 37);
    
    int shared_var = 100;
    printf("Shared var before fork: %d\n", shared_var);
    
    int child_pid = fork();
    
    if (child_pid == 0) {
        /* Child process */
        int my_pid = getpid();
        printf("Child: my PID=%d, parent_pid=%d\n", my_pid, parent_pid);
        
        /* Test 2: Memory independence (CoW) */
        write(1, "\nChild: modifying shared_var...\n", 34);
        shared_var = 200;
        printf("Child: shared_var=%d (should not affect parent)\n", shared_var);
        
        write(1, "Child: exiting...\n", 18);
        exit(42);
    } else if (child_pid > 0) {
        /* Parent process */
        printf("Parent: forked child PID=%d\n", child_pid);
        
        /* Wait a moment for child to modify its copy */
        for (int i = 0; i < 100000; i++) {
            asm volatile("nop");
        }
        
        /* Test 3: Verify memory independence */
        write(1, "\nParent: checking shared_var after child modifies it...\n", 57);
        printf("Parent: shared_var=%d (should still be 100)\n", shared_var);
        
        /* Wait for child */
        write(1, "Parent: waiting for child to exit...\n", 37);
        int status = 0;
        int exited_pid = wait(&status);
        printf("Parent: child %d exited with status %d\n", exited_pid, status);
        
        /* Test 4: Multiple children */
        write(1, "\n[Test 4] Creating multiple children...\n", 41);
        
        for (int i = 0; i < 2; i++) {
            int cpid = fork();
            if (cpid == 0) {
                /* Child */
                printf("Child %d: PID=%d\n", i, getpid());
                exit(0);
            } else {
                printf("Parent: created child %d with PID=%d\n", i, cpid);
                int st = 0;
                wait(&st);
                write(1, "Parent: child exited\n", 22);
            }
        }
    } else {
        write(1, "ERROR: fork failed\n", 19);
        exit(1);
    }
    
    write(1, "\n=== Fork Test Complete ===\n", 30);
    return 0;
}