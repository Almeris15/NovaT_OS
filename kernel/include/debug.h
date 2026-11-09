#ifndef DEBUG_H
#define DEBUG_H

#include <stdint.h>
#include <stdarg.h>

/* Debug log levels */
typedef enum {
    LOG_TRACE = 0,    /* Detailed trace information */
    LOG_DEBUG = 1,    /* Debug-level messages */
    LOG_INFO = 2,     /* Informational messages */
    LOG_WARN = 3,     /* Warning messages */
    LOG_ERROR = 4,    /* Error messages */
    LOG_FATAL = 5,    /* Fatal error messages */
    LOG_NONE = 6      /* Disable all logging */
} log_level_t;

/* Initialize debug system */
void debug_init(void);

/* Set minimum log level (messages below this level are ignored) */
void debug_set_level(log_level_t level);

/* Get current log level */
log_level_t debug_get_level(void);

/* Log a message at specified level */
void debug_log(log_level_t level, const char* file, int line, const char* func, const char* fmt, ...);

/* Simple formatted print to serial (no level/location prefix) */
void debug_print(const char* fmt, ...);

/* Debug-only serial output: compiled out unless DEBUG_BUILD is defined */
#ifdef DEBUG_BUILD
void serial_debug(const char* fmt, ...);
#else
static inline void serial_debug(const char* fmt, ...) { (void)fmt; }
#endif

/* Boot-phase tracking: announce a boot phase and optionally pause execution
 * if a pause phase is configured. This centralizes high-level boot progress
 * logging so tests can advance/inspect phases reliably. */
void debug_phase(const char* phase);

/* Configure a phase name to pause on (exact match). Pass NULL to disable. */
void debug_set_pause_phase(const char* phase_name);

/* Continue from a paused phase (clears the pause flag). */
void debug_continue_phase(void);

/* Convenience macros for logging */
#define LOG_TRACE(...) debug_log(LOG_TRACE, __FILE__, __LINE__, __func__, __VA_ARGS__)
#define LOG_DEBUG(...) debug_log(LOG_DEBUG, __FILE__, __LINE__, __func__, __VA_ARGS__)
#define LOG_INFO(...)  debug_log(LOG_INFO,  __FILE__, __LINE__, __func__, __VA_ARGS__)
#define LOG_WARN(...)  debug_log(LOG_WARN,  __FILE__, __LINE__, __func__, __VA_ARGS__)
#define LOG_ERROR(...) debug_log(LOG_ERROR, __FILE__, __LINE__, __func__, __VA_ARGS__)
#define LOG_FATAL(...) debug_log(LOG_FATAL, __FILE__, __LINE__, __func__, __VA_ARGS__)

/* Conditional debug macros (compiled out in release builds) */
#ifdef DEBUG_BUILD
    #define DEBUG_TRACE(...) LOG_TRACE(__VA_ARGS__)
    #define DEBUG_INFO(...)  LOG_DEBUG(__VA_ARGS__)
#else
    #define DEBUG_TRACE(...) do {} while(0)
    #define DEBUG_INFO(...)  do {} while(0)
#endif

/* Assert macro with logging */
#define DEBUG_ASSERT(expr) \
    do { \
        if (!(expr)) { \
            LOG_FATAL("Assertion failed: %s", #expr); \
            __asm__ __volatile__("cli; hlt"); \
        } \
    } while (0)

#endif
