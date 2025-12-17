/*
 * test_args_env.c - Test argc/argv and environment variables
 * Tests: command line argument passing, environment variable access
 */

#include "../kernel/libc.h"

/* Syscall number for getenv */
#define SYS_GETENV 42
#define SYS_SETENV 43

int getenv_syscall(const char* name, char* buf, int buflen) {
    return syscall(SYS_GETENV, name, buf, buflen);
}

int setenv_syscall(const char* name, const char* value) {
    return syscall(SYS_SETENV, name, value);
}

int main(int argc, char* argv[]) {
    write(1, "=== Arguments and Environment Test ===\n", 40);
    
    /* Test 1: argc/argv */
    write(1, "\n[Test 1] Printing argc and argv...\n", 36);
    printf("argc = %d\n", argc);
    
    for (int i = 0; i < argc; i++) {
        printf("  argv[%d] = %s\n", i, argv[i]);
    }
    
    /* Test 2: Verify arguments match what was passed */
    write(1, "\n[Test 2] Verifying arguments...\n", 33);
    if (argc > 1) {
        printf("First argument: %s (length=%d)\n", argv[1], strlen(argv[1]));
        printf("First arg first char: '%c' (0x%02x)\n", argv[1][0], argv[1][0]);
    } else {
        write(1, "No arguments passed\n", 20);
    }
    
    /* Test 3: Try getting environment variable */
    write(1, "\n[Test 3] Testing environment variables...\n", 44);
    char env_buf[256];
    
    int rc = getenv_syscall("PATH", env_buf, sizeof(env_buf));
    if (rc >= 0) {
        printf("PATH=%s\n", env_buf);
    } else {
        write(1, "PATH not set\n", 13);
    }
    
    rc = getenv_syscall("USER", env_buf, sizeof(env_buf));
    if (rc >= 0) {
        printf("USER=%s\n", env_buf);
    } else {
        write(1, "USER not set\n", 13);
    }
    
    /* Test 4: Set an environment variable */
    write(1, "\n[Test 4] Setting custom environment variable...\n", 50);
    rc = setenv_syscall("MYVAR", "test_value");
    printf("setenv(MYVAR, test_value) returned: %d\n", rc);
    
    rc = getenv_syscall("MYVAR", env_buf, sizeof(env_buf));
    if (rc >= 0) {
        printf("MYVAR=%s\n", env_buf);
    } else {
        write(1, "MYVAR not found\n", 16);
    }
    
    /* Test 5: String manipulation */
    write(1, "\n[Test 5] String operations...\n", 31);
    const char* test_str = "Hello World";
    printf("strlen(\"%s\") = %d\n", test_str, strlen(test_str));
    
    char buf[32];
    memcpy(buf, test_str, strlen(test_str));
    buf[strlen(test_str)] = '\0';
    printf("After memcpy: %s\n", buf);
    
    write(1, "\n=== Args/Env Test Complete ===\n", 32);
    return 0;
}
