/* calc.c - Simple calculator for NovaT OS */

#include "libc/libc.h"

#define MAXLINE 256

static int isdigit(int c) { return c >= '0' && c <= '9'; }

static int atoi(const char* s) {
    int n = 0, neg = 0;
    if (*s == '-') { neg = 1; s++; }
    while (isdigit(*s)) {
        n = n * 10 + (*s - '0');
        s++;
    }
    return neg ? -n : n;
}

static void ltoa(long n, char* s, size_t size) {
    if (n == 0) {
        strlcpy(s, "0", size);
        return;
    }
    int neg = (n < 0);
    if (neg) n = -n;
    
    char buf[32], *p = buf + sizeof(buf);
    *--p = '\0';
    while (n > 0) {
        *--p = '0' + (n % 10);
        n /= 10;
    }
    if (neg) *--p = '-';
    strlcpy(s, p, size);
}

static int parse_expr(const char* expr, long* result) {
    long a = 0, b = 0;
    char op = 0;
    int n = 0;
    while (*expr == ' ') expr++;
    while (*expr >= '0' && *expr <= '9') { a = a * 10 + (*expr - '0'); expr++; n++; }
    while (*expr == ' ') expr++;
    if (*expr == '+' || *expr == '-' || *expr == '*' || *expr == '/') { op = *expr; expr++; }
    while (*expr == ' ') expr++;
    while (*expr >= '0' && *expr <= '9') { b = b * 10 + (*expr - '0'); expr++; n++; }
    if (n < 2) return -1;
    
    switch (op) {
        case '+': *result = a + b; return 0;
        case '-': *result = a - b; return 0;
        case '*': *result = a * b; return 0;
        case '/': 
            if (b == 0) {
                printf("Error: Division by zero\n");
                return -1;
            }
            *result = a / b; 
            return 0;
        case '%': 
            if (b == 0) {
                printf("Error: Division by zero\n");
                return -1;
            }
            *result = a % b; 
            return 0;
        default: return -1;
    }
}

int main(int argc, char* argv[]) {
    printf("NovaT Calculator v1.0\n");
    printf("Usage: calc <num> <op> <num>\n");
    printf("  Operations: +, -, *, /, %%\n");
    printf("  Example: calc 10 + 5\n\n");
    
    if (argc < 4) {
        printf("Not enough arguments\n");
        return 1;
    }
    
    char expr[MAXLINE] = "";
    for (int i = 1; i < argc; i++) {
        if (i > 1) strcat(expr, " ");
        strcat(expr, argv[i]);
    }
    
    long result;
    if (parse_expr(expr, &result) != 0) {
        printf("Invalid expression\n");
        return 1;
    }
    
    char result_str[32];
    ltoa(result, result_str, sizeof(result_str));
    printf("Result: %s\n", result_str);
    
    return 0;
}