#include <lib/string.h>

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
    /* Simple implementation - just copy format string for now */
    size_t i = 0;
    while (i < size - 1 && fmt[i]) {
        buf[i] = fmt[i];
        i++;
    }
    if (size > 0) {
        buf[i] = '\0';
    }
    return i;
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
