#include <lib/debug.h>
#include <drivers/serial.h>
#include <stdarg.h>
#include <lib/string.h>

/* Current log level */
static log_level_t current_log_level = LOG_INFO;
static int debug_initialized = 0;
/* Pause control for boot phases */
static const char* pause_phase = NULL;
static volatile int pause_continue = 0;

/* Log level names */
static const char* log_level_names[] = {
    [LOG_TRACE] = "TRACE",
    [LOG_DEBUG] = "DEBUG",
    [LOG_INFO]  = "INFO ",
    [LOG_WARN]  = "WARN ",
    [LOG_ERROR] = "ERROR",
    [LOG_FATAL] = "FATAL"
};

/* Initialize debug system */
void debug_init(void) {
    if (!debug_initialized) {
        serial_init();
        debug_initialized = 1;
        LOG_INFO("Debug system initialized");
    }
}

/* Set minimum log level */
void debug_set_level(log_level_t level) {
    if (level <= LOG_NONE) {
        current_log_level = level;
    }
}

void debug_set_pause_phase(const char* phase_name) {
    pause_phase = phase_name;
    pause_continue = 0;
    if (phase_name) {
        LOG_INFO("Debug pause phase set to %s", phase_name);
    } else {
        LOG_INFO("Debug pause phase cleared");
    }
}

void debug_continue_phase(void) {
    pause_continue = 1;
}

void debug_phase(const char* phase) {
    LOG_INFO("BOOT_PHASE: %s", phase);
    if (pause_phase && strcmp(pause_phase, phase) == 0) {
        LOG_INFO("Paused at phase '%s' - waiting for continue...", phase);
        while (!pause_continue) {
            __asm__ __volatile__("pause");
        }
        LOG_INFO("Continuing from phase '%s'", phase);
    }
}

/* Get current log level */
log_level_t debug_get_level(void) {
    return current_log_level;
}

/* Extract filename from path */
static const char* basename(const char* path) {
    const char* base = path;
    while (*path) {
        if (*path == '/' || *path == '\\') {
            base = path + 1;
        }
        path++;
    }
    return base;
}

/* Log a message */
void debug_log(log_level_t level, const char* file, int line, const char* func, const char* fmt, ...) {
    /* Skip if below current log level */
    if (level < current_log_level || level >= LOG_NONE) {
        return;
    }
    
    /* Output log level */
    serial_puts("[");
    serial_puts(log_level_names[level]);
    serial_puts("] ");
    
    /* Output location info for warnings and errors */
    if (level >= LOG_WARN) {
        serial_puts(basename(file));
        serial_puts(":");
        serial_printf("%d ", line);
        serial_puts(func);
        serial_puts("() - ");
    }
    
    /* Output formatted message */
    va_list args;
    va_start(args, fmt);
    
    for (const char* p = fmt; *p; p++) {
        if (*p == '%' && *(p + 1)) {
            p++;
            /* Skip length modifiers (e.g. %lx, %lu) */
            if (*p == 'l') p++;
            switch (*p) {
                case 'd': {
                    int value = va_arg(args, int);
                    serial_printf("%d", value);
                    break;
                }
                case 'u': {
                    uint32_t value = va_arg(args, uint32_t);
                    serial_printf("%d", value);
                    break;
                }
                case 'x': {
                    uint64_t value = va_arg(args, uint64_t);
                    /* Print 64-bit hex directly (avoid recursion via serial_printf) */
                    for (int i = 60; i >= 0; i -= 4) {
                        uint8_t nibble = (uint8_t)((value >> i) & 0xF);
                        serial_putc(nibble < 10 ? '0' + nibble : 'a' + nibble - 10);
                    }
                    break;
                }
                case 'p': {
                    uint64_t value = va_arg(args, uint64_t);
                    serial_putc('0');
                    serial_putc('x');
                    for (int i = 60; i >= 0; i -= 4) {
                        uint8_t nibble = (uint8_t)((value >> i) & 0xF);
                        serial_putc(nibble < 10 ? '0' + nibble : 'a' + nibble - 10);
                    }
                    break;
                }
                case 's': {
                    const char* str = va_arg(args, const char*);
                    if (str) serial_puts(str);
                    else serial_puts("(null)");
                    break;
                }
                case 'c': {
                    int ch = va_arg(args, int);
                    serial_putc((char)ch);
                    break;
                }
                case '%': {
                    serial_putc('%');
                    break;
                }
                default:
                    serial_putc('%');
                    serial_putc(*p);
                    break;
            }
        } else {
            serial_putc(*p);
        }
    }
    
    serial_putc('\n');
    va_end(args);
}

/* Simple formatted print to serial (no level/location prefix) */
void debug_print(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    for (const char* p = fmt; *p; p++) {
        if (*p == '%' && *(p + 1)) {
            p++;
            switch (*p) {
                case 'd': {
                    int value = va_arg(args, int);
                    serial_printf("%d", value);
                    break;
                }
                case 's': {
                    const char* str = va_arg(args, const char*);
                    if (str) serial_puts(str);
                    else serial_puts("(null)");
                    break;
                }
                case 'c': {
                    int ch = va_arg(args, int);
                    serial_putc((char)ch);
                    break;
                }
                case '%': {
                    serial_putc('%');
                    break;
                }
                default:
                    serial_putc('%');
                    serial_putc(*p);
                    break;
            }
        } else {
            serial_putc(*p);
        }
    }
    va_end(args);
}

#ifdef DEBUG_BUILD
/* Debug-only serial output: compiled in only when DEBUG_BUILD is defined */
void serial_debug(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    for (const char* p = fmt; *p; p++) {
        if (*p == '%' && *(p + 1)) {
            p++;
            switch (*p) {
                case 'd': {
                    int value = va_arg(args, int);
                    serial_printf("%d", value);
                    break;
                }
                case 's': {
                    const char* str = va_arg(args, const char*);
                    if (str) serial_puts(str);
                    else serial_puts("(null)");
                    break;
                }
                case 'c': {
                    int ch = va_arg(args, int);
                    serial_putc((char)ch);
                    break;
                }
                case '%': {
                    serial_putc('%');
                    break;
                }
                default:
                    serial_putc('%');
                    serial_putc(*p);
                    break;
            }
        } else {
            serial_putc(*p);
        }
    }
    va_end(args);
}
#endif
