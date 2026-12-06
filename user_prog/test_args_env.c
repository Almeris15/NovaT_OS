/*
 * test_args_env.c - Test argc/argv and environment variables
 * Tests: command line argument passing, environment variable access
 */

#include "libc/libc.h"

int main(int argc, char* argv[], char* envp[]) {
    __libc_init_env(envp);
    write(1, "[U0] packaged argv/env launch\n", sizeof("[U0] packaged argv/env launch\n") - 1);
    if (argc >= 3 && argv && strcmp(argv[1], "alpha") == 0 && strcmp(argv[2], "beta") == 0) {
        write(1, "[U0] argv alpha beta PASSED\n", sizeof("[U0] argv alpha beta PASSED\n") - 1);
    } else {
        write(1, "[U0] argv FAILED\n", sizeof("[U0] argv FAILED\n") - 1);
    }
    write(1, "=== Arguments and Environment Test ===\n", 41);
    
    /* Test 1: argc/argv */
    write(1, "\n[Test 1] Printing argc and argv...\n", 37);
    printf("argc = %d\n", argc);
    
    for (int i = 0; i < argc; i++) {
        printf("  argv[%d] = %s\n", i, argv[i]);
    }
    
    /* Test 2: Verify arguments match what was passed */
    write(1, "\n[Test 2] Verifying arguments...\n", 34);
    if (argc > 1) {
        printf("First argument: %s (length=%u)\n", argv[1], (unsigned)strlen(argv[1]));
        printf("First arg first char: '%c' (0x%02x)\n", argv[1][0], argv[1][0]);
    } else {
        write(1, "No arguments passed\n", 21);
    }
    
    /* Test 3: Try getting environment variable */
    write(1, "\n[Test 3] Testing environment variables...\n", 45);
    
    const char* path_val = getenv("PATH");
    if (path_val) {
        printf("PATH=%s\n", path_val);
        if (strcmp(path_val, "/bin") == 0) {
            write(1, "[U0] env PATH=/bin PASSED\n", sizeof("[U0] env PATH=/bin PASSED\n") - 1);
        }
    } else {
        write(1, "PATH not set\n", 14);
    }
    
    const char* user_val = getenv("USER");
    if (user_val) {
        printf("USER=%s\n", user_val);
    } else {
        write(1, "USER not set\n", 14);
    }
    
    /* Test 4: Set an environment variable */
    write(1, "\n[Test 4] Setting custom environment variable...\n", 51);
    int rc = setenv("MYVAR", "test_value", 1);
    printf("setenv(MYVAR, test_value) returned: %d\n", rc);
    
    const char* myvar_val = getenv("MYVAR");
    if (myvar_val) {
        printf("MYVAR=%s\n", myvar_val);
    } else {
        write(1, "MYVAR not found\n", 17);
    }
    
    /* Test 5: String manipulation */
    write(1, "\n[Test 5] String operations...\n", 32);
    const char* test_str = "Hello World";
    printf("strlen(\"%s\") = %u\n", test_str, (unsigned)strlen(test_str));
    
    char buf[32];
    strlcpy(buf, test_str, sizeof(buf));
    printf("After strlcpy: %s\n", buf);
    
    write(1, "\n=== Args/Env Test Complete ===\n", 33);
    return 0;
}

/* The kernel places argc/argv/envp on the initial user stack. Pass them to
 * main and terminate through SYS_EXIT instead of returning into no man's land. */
__attribute__((naked, used)) void _start(void) {
    __asm__ __volatile__(
        "xorl %ebp, %ebp\n\t"
        "movq (%rsp), %rdi\n\t"
        "leaq 8(%rsp), %rsi\n\t"
        "leaq 8(%rsi,%rdi,8), %rdx\n\t"
        "andq $-16, %rsp\n\t"
        "call main\n\t"
        "movl %eax, %edi\n\t"
        "xorl %eax, %eax\n\t"
        "syscall\n\t"
        "1: jmp 1b\n\t");
}