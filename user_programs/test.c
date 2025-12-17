/* Test program that exercises multiple features */
#include "../kernel/libc.h"

int main(int argc, const char** argv) {
    printf("=== Test Program ===\n");
    printf("PID: %d\n", getpid());
    
    /* Test string functions */
    char buf[128];
    strcpy(buf, "Hello ");
    strcat(buf, "World");
    printf("String concat: %s\n", buf);
    
    /* Test sprintf */
    snprintf(buf, sizeof(buf), "Number: %d, Hex: 0x%x", 42, 255);
    printf("snprintf: %s\n", buf);
    
    /* Test abs/min/max */
    printf("abs(-42) = %d\n", abs(-42));
    printf("min(10, 20) = %d\n", min(10, 20));
    printf("max(10, 20) = %d\n", max(10, 20));
    
    /* Test argv parsing */
    if (argc > 1) {
        printf("Your arguments:\n");
        for (int i = 1; i < argc; i++) {
            printf("  %d: '%s' (len=%d)\n", i, argv[i], strlen(argv[i]));
        }
    }
    
    /* Test string comparison */
    if (argc > 1 && strcmp(argv[1], "verbose") == 0) {
        printf("Verbose mode enabled!\n");
    }
    
    printf("Test complete!\n");
    exit(0);
    return 0;
}
