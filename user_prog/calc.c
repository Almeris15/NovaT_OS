/* calc.c - Simple calculator for NovaT OS */

#include "libc/libc.h"

#define MAXLINE 256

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
            if (b == 0) { printf("Error: Division by zero\n"); return -1; }
            *result = a / b; return 0;
        case '%':
            if (b == 0) { printf("Error: Division by zero\n"); return -1; }
            *result = a % b; return 0;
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
        exit(1);
    }

    char expr[MAXLINE] = "";
    for (int i = 1; i < argc; i++) {
        if (i > 1) strcat(expr, " ");
        strcat(expr, argv[i]);
    }

    long result;
    if (parse_expr(expr, &result) != 0) {
        printf("Invalid expression\n");
        exit(1);
    }

    char result_str[32];
    ltoa(result, result_str, sizeof(result_str));
    printf("Result: %s\n", result_str);

    exit(0);
}
