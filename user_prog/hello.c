/* Simple hello world program with argc/argv support */
#include "libc/libc.h"

int main(int argc, const char** argv) {
    printf("Hello from user mode!\n");
    printf("argc = %d\n", argc);
    
    for (int i = 0; i < argc; i++) {
        printf("argv[%d] = %s\n", i, argv[i]);
    }
    
    /* Test malloc */
    char* buf = (char*)malloc(256);
    if (buf) {
        strlcpy(buf, "This string was allocated with malloc", 256);
        printf("Allocated: %s\n", buf);
        free(buf);
    }
    
    printf("Goodbye!\n");
    exit(0);
    return 0;
}
