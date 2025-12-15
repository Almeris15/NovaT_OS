#ifndef _PANIC_H
#define _PANIC_H

#include "console.h"
#include "serial.h"

/* Kernel panic - prints error and halts */
void kernel_panic(const char* msg, const char* file, int line);

/* Assert macro */
#define ASSERT(condition) \
    do { \
        if (!(condition)) { \
            kernel_panic("Assertion failed: " #condition, __FILE__, __LINE__); \
        } \
    } while (0)

/* Panic macro */
#define PANIC(msg) kernel_panic(msg, __FILE__, __LINE__)

#endif
