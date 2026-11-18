#ifndef _KDUMP_H
#define _KDUMP_H

#include <stdint.h>

/* Kernel crash dump infrastructure
 * 
 * Provides:
 *   - Capture of kernel state on panic/crash
 *   - Write crash dump to serial port
 *   - Write crash dump to disk
 *   - SysRQ magic key handler for debug dumps
 *   - Per-CPU profiling via timer IRQ
 *   - Lock contention tracking and deadlock detection
 *
 * Usage:
 *   - kdump_init() called during kernel initialization
 *   - On panic, kdump_capture() automatically called
 *   - SysRQ keys: 'h' (help), 'c' (crash), 'l' (lock info),
 *     'p' (CPU info), 't' (task list), 'm' (memory info)
 */

/* SysRQ magic key codes */
#define SYSRQ_HELP     'h'
#define SYSRQ_CRASH    'c'
#define SYSRQ_LOCKS    'l'
#define SYSRQ_CPUINFO  'p'
#define SYSRQ_TASKS    't'
#define SYSRQ_MEMINFO  'm'
#define SYSRQ_REBOOT   'b'
#define SYSRQ_POWEROFF 'o'
#define SYSRQ_SHOWREG  'r'

/* Crash dump capture flags */
#define KDUMP_REGISTERS   (1 << 0)
#define KDUMP_TASKS       (1 << 1)
#define KDUMP_MEMORY      (1 << 2)
#define KDUMP_LOCKS       (1 << 3)
#define KDUMP_CPU_INFO    (1 << 4)
#define KDUMP_ALL         0xFFFFFFFF

/* Maximum crash dump size */
#define KDUMP_MAX_SIZE    (256 * 1024)  /* 256 KiB; dumps are a few KiB of text */

/* Initialize kdump infrastructure */
void kdump_init(void);

/* Capture kernel state (called on panic)
 * Captures registers, task list, memory info into crash buffer */
void kdump_capture(uint32_t flags);

/* Write crash dump to serial port */
void kdump_write_serial(void);

/* Write crash dump to disk (via /mem/ crash dump file) */
void kdump_write_disk(const char* path);

/* Register SysRQ handler */
void kdump_register_sysrq(void);

/* Handle SysRQ magic key */
void kdump_handle_sysrq(char key);

/* Trigger crash dump */
void kdump_trigger_crash(const char* reason);

/* Get crash dump information */
const char* kdump_get_status(void);
int kdump_get_crash_count(void);

/* Lock contention tracking */
void kdump_track_lock(void* lock_addr, const char* name, const char* file, int line);
void kdump_track_lock_release(void* lock_addr);
void kdump_check_deadlocks(void);

/* Per-CPU profiling */
void kdump_profiler_init(void);
void kdump_profiler_sample(void);
void kdump_profiler_dump(void);

/* Register a crash callback (called before dump) */
typedef void (*kdump_callback_t)(void* data);
void kdump_register_callback(kdump_callback_t cb, void* data);

/* Crash info structure */
typedef struct {
    uint64_t rip;
    uint64_t rsp;
    uint64_t error_code;
    uint64_t fault_addr;
    uint32_t vector;
    int crash_count;
    uint64_t timestamp;
    char reason[256];
} crash_info_t;

/* Get crash info */
crash_info_t* kdump_get_crash_info(void);

/* Panic handler wrapper - calls kdump before panic */
void kdump_panic(const char* msg, const char* file, int line);

#endif
