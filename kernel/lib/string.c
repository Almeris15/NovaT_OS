#include <lib/string.h>
#include <stdarg.h>
#include <stdint.h>

void* memset(void* dest, int c, size_t n) {
    unsigned char* p = (unsigned char*)dest;
    for (size_t i = 0; i < n; i++) {
        p[i] = (unsigned char)c;
    }
    return dest;
}

void* memcpy(void* dest, const void* src, size_t n) {
    unsigned char* d = (unsigned char*)dest;
    const unsigned char* s = (const unsigned char*)src;
    for (size_t i = 0; i < n; i++) {
        d[i] = s[i];
    }
    return dest;
}

int safe_memcpy(void* dest, size_t dest_size, const void* src, size_t n) {
    if (n > dest_size) return -1;
    /* Use existing memcpy implementation */
    memcpy(dest, src, n);
    return 0;
}

int memcmp(const void* s1, const void* s2, size_t n) {
    const unsigned char* p1 = (const unsigned char*)s1;
    const unsigned char* p2 = (const unsigned char*)s2;
    for (size_t i = 0; i < n; i++) {
        if (p1[i] != p2[i]) {
            return p1[i] - p2[i];
        }
    }
    return 0;
}

size_t strlen(const char* str) {
    size_t len = 0;
    while (str[len]) len++;
    return len;
}

char* strcpy(char* dest, const char* src) {
    char* d = dest;
    while ((*d++ = *src++));
    return dest;
}

char* strncpy(char* dest, const char* src, size_t n) {
    size_t i;
    for (i = 0; i < n && src[i] != '\0'; i++) {
        dest[i] = src[i];
    }
    for (; i < n; i++) {
        dest[i] = '\0';
    }
    return dest;
}

int strcmp(const char* s1, const char* s2) {
    while (*s1 && (*s1 == *s2)) {
        s1++;
        s2++;
    }
    return *(unsigned char*)s1 - *(unsigned char*)s2;
}

int strncmp(const char* s1, const char* s2, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (s1[i] != s2[i]) {
            return (unsigned char)s1[i] - (unsigned char)s2[i];
        }
        if (s1[i] == '\0') {
            return 0;
        }
    }
    return 0;
}

int snprintf(char* buf, size_t size, const char* fmt, ...) {
    if (!buf || size == 0 || !fmt) return 0;

    va_list args;
    va_start(args, fmt);

    size_t out = 0;
    char digits[24];

#define SN_PUT(ch) do {                     \
        if (out + 1 < size) buf[out] = (ch); \
        out++;                               \
    } while (0)

    while (*fmt) {
        if (*fmt != '%') {
            SN_PUT(*fmt++);
            continue;
        }
        fmt++;

        int left = 0;
        int zero = 0;
        int width = 0;
        while (*fmt == '-' || *fmt == '0' || *fmt == '+' || *fmt == ' ') {
            if (*fmt == '-') left = 1;
            if (*fmt == '0') zero = 1;
            fmt++;
        }
        while (*fmt >= '0' && *fmt <= '9') {
            width = width * 10 + (*fmt - '0');
            fmt++;
        }
        int longs = 0;
        while (*fmt == 'l') {
            longs++;
            fmt++;
        }
        char conv = *fmt ? *fmt++ : '\0';

        if (conv == '%') {
            SN_PUT('%');
            continue;
        }
        if (conv == 'c') {
            SN_PUT((char)va_arg(args, int));
            continue;
        }
        if (conv == 's') {
            const char* s = va_arg(args, const char*);
            if (!s) s = "(null)";
            size_t len = strlen(s);
            int pad = (width > (int)len) ? width - (int)len : 0;
            if (!left) for (int i = 0; i < pad; i++) SN_PUT(' ');
            for (size_t i = 0; i < len; i++) SN_PUT(s[i]);
            if (left) for (int i = 0; i < pad; i++) SN_PUT(' ');
            continue;
        }

        uint64_t value = 0;
        int negative = 0;
        int base = 10;
        int upper = 0;

        if (conv == 'd' || conv == 'i') {
            int64_t signed_value;
            if (longs >= 2) signed_value = va_arg(args, long long);
            else if (longs == 1) signed_value = va_arg(args, long);
            else signed_value = va_arg(args, int);
            if (signed_value < 0) {
                negative = 1;
                value = (uint64_t)(-(signed_value + 1)) + 1;
            } else {
                value = (uint64_t)signed_value;
            }
        } else if (conv == 'u' || conv == 'x' || conv == 'X') {
            if (conv != 'u') {
                base = 16;
                upper = (conv == 'X');
            }
            if (longs >= 2) value = va_arg(args, unsigned long long);
            else if (longs == 1) value = va_arg(args, unsigned long);
            else value = va_arg(args, unsigned int);
        } else if (conv == 'p') {
            base = 16;
            zero = 1;
            width = 16;
            value = (uint64_t)(uintptr_t)va_arg(args, void*);
        } else {
            SN_PUT('%');
            SN_PUT(conv);
            continue;
        }

        int n = 0;
        if (value == 0) {
            digits[n++] = '0';
        } else {
            while (value) {
                unsigned int d = (unsigned int)(value % (uint64_t)base);
                int digit = (d < 10)
                    ? (int)('0' + (int)d)
                    : (int)((upper ? 'A' : 'a') + (int)d - 10);
                digits[n++] = (char)digit;
                value /= (uint64_t)base;
            }
        }

        int total = n + (negative ? 1 : 0);
        int pad = (width > total) ? width - total : 0;
        if (!left && !zero) for (int i = 0; i < pad; i++) SN_PUT(' ');
        if (negative) SN_PUT('-');
        if (!left && zero) for (int i = 0; i < pad; i++) SN_PUT('0');
        for (int i = n - 1; i >= 0; i--) SN_PUT(digits[i]);
        if (left) for (int i = 0; i < pad; i++) SN_PUT(' ');
    }

#undef SN_PUT
    va_end(args);

    buf[(out < size) ? out : (size - 1)] = '\0';
    return (int)out;
}

char* strchr(const char* s, int c) {
    while (*s != '\0') {
        if (*s == (char)c) {
            return (char*)s;
        }
        s++;
    }
    if ((char)c == '\0') {
        return (char*)s;
    }
    return NULL;
}

char* strrchr(const char* s, int c) {
    const char* last = NULL;
    while (*s != '\0') {
        if (*s == (char)c) {
            last = s;
        }
        s++;
    }
    if ((char)c == '\0') {
        return (char*)s;
    }
    return (char*)last;
}

/* Safe copy that always NUL-terminates. Returns length of src. */
size_t strlcpy(char* dest, const char* src, size_t size) {
    size_t src_len = 0;
    while (src[src_len]) src_len++;
    if (size == 0) return src_len;
    size_t copy_len = (src_len >= size) ? (size - 1) : src_len;
    for (size_t i = 0; i < copy_len; i++) dest[i] = src[i];
    dest[copy_len] = '\0';
    return src_len;
}
