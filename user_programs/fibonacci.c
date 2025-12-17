/* Fibonacci program using malloc and printf */
#include "../kernel/libc.h"

int main(int argc, const char** argv) {
    printf("Fibonacci Generator\n");
    
    int n = 10;
    if (argc > 1) {
        /* Simple atoi conversion */
        const char* s = argv[1];
        n = 0;
        while (*s >= '0' && *s <= '9') {
            n = n * 10 + (*s - '0');
            s++;
        }
    }
    
    printf("Computing first %d Fibonacci numbers...\n", n);
    
    /* Allocate array for results */
    int* fib = (int*)malloc(sizeof(int) * n);
    if (!fib) {
        printf("Error: malloc failed\n");
        exit(1);
    }
    
    /* Compute Fibonacci sequence */
    if (n >= 1) fib[0] = 0;
    if (n >= 2) fib[1] = 1;
    for (int i = 2; i < n; i++) {
        fib[i] = fib[i-1] + fib[i-2];
    }
    
    /* Print results */
    printf("Sequence: ");
    for (int i = 0; i < n; i++) {
        printf("%d ", fib[i]);
    }
    printf("\n");
    
    free(fib);
    exit(0);
    return 0;
}
