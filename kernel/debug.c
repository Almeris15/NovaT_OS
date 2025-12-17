#include "debug.h"
#include "serial.h"
#include <stdarg.h>

/* Current log level */
static log_level_t current_log_level = LOG_INFO;
static int debug_initialized = 0;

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
        LOG_INFO("Log level set to %d", level);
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
                    serial_printf("%x", value);
                    break;
                }
                case 'p': {
                    uint64_t value = va_arg(args, uint64_t);
                    serial_printf("%x", value);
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
