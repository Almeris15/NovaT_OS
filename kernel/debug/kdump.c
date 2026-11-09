#include <debug/kdump.h>
#include <debug.h>
#include <drivers/serial.h>
#include <task/task.h>
#include <task/scheduler.h>
#include <panic.h>
#include <mm/vmm.h>
#include <arch/x86_64/apic.h>
#include <arch/x86_64/cpuid.h>
#include <stdint.h>
#include <string.h>
#include <stdarg.h>
#include <stdbool.h>

/* Read TSC (Time Stamp Counter) */
static inline uint64_t read_tsc(void) {
    uint64_t tsc;
    __asm__ __volatile__("rdtsc" : "=A"(tsc));
    return tsc;
}

/* Get CPU ID from APIC */
static inline int get_cpu_id(void) {
    uint64_t id = apic_read(APIC_ID);
    return (int)(id >> 24);
}

/* Crash dump buffer */
static uint8_t kdump_buffer[KDUMP_MAX_SIZE];
static volatile int kdump_initialized = 0;
static volatile int kdump_capturing = 0;
static int kdump_crash_count = 0;
static crash_info_t kdump_crash_info = {0};

/* Lock tracking */
#define MAX_LOCKS 64
typedef struct {
    void* addr;
    char name[32];
    char file[64];
    int line;
    int held;
    uint64_t acquired_tick;
} lock_track_t;

static lock_track_t kdump_locks[MAX_LOCKS];
static int kdump_lock_count = 0;

/* Per-CPU profiling */
#define PROFILE_SAMPLES 1024
static uint64_t kdump_profile_pc[PROFILE_SAMPLES];
static int kdump_profile_index = 0;
static int kdump_profile_enabled = 0;

/* Crash callbacks */
#define MAX_CALLBACKS 8
static kdump_callback_t kdump_callbacks[MAX_CALLBACKS];
static void* kdump_callback_data[MAX_CALLBACKS];
static int kdump_callback_count = 0;

/* SysRQ registered flag */
static int kdump_sysrq_registered = 0;

/* Initialize kdump infrastructure */
void kdump_init(void) {
    kdump_initialized = 1;
    kdump_crash_count = 0;
    kdump_lock_count = 0;
    kdump_profile_index = 0;
    
    LOG_INFO("[KDUMP] Kernel crash dump initialized");
    LOG_INFO("[KDUMP] Buffer size: %d bytes", KDUMP_MAX_SIZE);
    
    kdump_register_sysrq();
}

/* Register crash callback */
void kdump_register_callback(kdump_callback_t cb, void* data) {
    if (kdump_callback_count < MAX_CALLBACKS) {
        kdump_callbacks[kdump_callback_count] = cb;
        kdump_callback_data[kdump_callback_count] = data;
        kdump_callback_count++;
    }
}

/* Capture kernel state on crash */
void kdump_capture(uint32_t flags) {
    if (!kdump_initialized || kdump_capturing) return;
    kdump_capturing = 1;
    
    crash_info_t* info = &kdump_crash_info;
    info->crash_count = ++kdump_crash_count;
    
    /* Capture registers */
    __asm__ __volatile__(
        "mov %%rax, %0\n\t"
        "mov %%rbx, %1\n\t"
        "mov %%rcx, %2\n\t"
        "mov %%rdx, %3\n\t"
        "mov %%rsi, %4\n\t"
        "mov %%rdi, %5\n\t"
        "mov %%rbp, %6\n\t"
        "mov %%rsp, %7\n\t"
        "mov %%rip, %8\n\t"
        : "=r"(info->rip), "=r"(info->rsp),
          : : "memory"
    );
    
    /* Capture timestamp */
    info->timestamp = read_tsc();
    
    /* Capture CPU info */
    cpuid_regs_t cpuid_regs;
    cpuid(0, &cpuid_regs);
    
    /* Write crash info to buffer */
    uint8_t* buf = kdump_buffer;
    int offset = 0;
    
    /* Header */
    const char* header = "=== KERNEL CRASH DUMP ===\n";
    memcpy(buf + offset, header, strlen(header));
    offset += strlen(header);
    
    /* Crash info */
    char info_str[512];
    snprintf(info_str, sizeof(info_str),
        "Crash #%d\nRIP: 0x%lx\nRSP: 0x%lx\n"
        "Timestamp: %lu\nCPU: %d\n",
        info->crash_count, info->rip, info->rsp,
        info->timestamp, get_cpu_id());
    memcpy(buf + offset, info_str, strlen(info_str));
    offset += strlen(info_str);
    
    /* Capture task list if requested */
    if (flags & KDUMP_TASKS) {
        const char* task_header = "\n--- TASK LIST ---\n";
        memcpy(buf + offset, task_header, strlen(task_header));
        offset += strlen(task_header);
        
        /* List all tasks */
        task_list_all();
    }
    
    /* Capture memory info if requested */
    if (flags & KDUMP_MEMORY) {
        const char* mem_header = "\n--- MEMORY INFO ---\n";
        memcpy(buf + offset, mem_header, strlen(mem_header));
        offset += strlen(mem_header);
        
        /* Memory statistics */
        char mem_str[128];
        snprintf(mem_str, sizeof(mem_str),
            "Heap: %d bytes allocated\nPage frames: %d\n",
            0, 0);  /* TODO: Get actual values from heap/mm */
        memcpy(buf + offset, mem_str, strlen(mem_str));
        offset += strlen(mem_str);
    }
    
    /* Capture lock info if requested */
    if (flags & KDUMP_LOCKS) {
        const char* lock_header = "\n--- LOCKS ---\n";
        memcpy(buf + offset, lock_header, strlen(lock_header));
        offset += strlen(lock_header);
        
        for (int i = 0; i < kdump_lock_count; i++) {
            lock_track_t* lock = &kdump_locks[i];
            char lock_str[128];
            snprintf(lock_str, sizeof(lock_str),
                "Lock %p: %s (held=%d, file=%s:%d)\n",
                lock->addr, lock->name, lock->held, lock->file, lock->line);
            memcpy(buf + offset, lock_str, strlen(lock_str));
            offset += strlen(lock_str);
        }
    }
    
    /* Capture CPU profiling if enabled */
    if (flags & KDUMP_CPU_INFO && kdump_profile_enabled) {
        const char* prof_header = "\n--- CPU PROFILING ---\n";
        memcpy(buf + offset, prof_header, strlen(prof_header));
        offset += strlen(prof_header);
        
        for (int i = 0; i < kdump_profile_index && i < 100; i++) {
            char prof_str[32];
            snprintf(prof_str, sizeof(prof_str), "PC: 0x%lx\n", kdump_profile_pc[i]);
            memcpy(buf + offset, prof_str, strlen(prof_str));
            offset += strlen(prof_str);
        }
    }
    
    /* Call crash callbacks */
    for (int i = 0; i < kdump_callback_count; i++) {
        if (kdump_callbacks[i]) {
            kdump_callbacks[i](kdump_callback_data[i]);
        }
    }
    
    kdump_capturing = 0;
}

/* Write crash dump to serial port */
void kdump_write_serial(void) {
    if (!kdump_initialized) return;
    
    const char* msg = "=== KERNEL CRASH DUMP ===\n";
    serial_puts(msg);
    
    crash_info_t* info = kdump_get_crash_info();
    if (info) {
        char buf[128];
        snprintf(buf, sizeof(buf), "Crash #%d at RIP: 0x%lx\n", info->crash_count, info->rip);
        serial_puts(buf);
    }
    
    /* Write crash buffer contents to serial */
    uint8_t* buf = kdump_buffer;
    int offset = 0;
    while (offset < KDUMP_MAX_SIZE && buf[offset] != '\0') {
        serial_putc(buf[offset]);
        offset++;
    }
    
    serial_puts("\n=== END CRASH DUMP ===\n");
}

/* Write crash dump to disk */
void kdump_write_disk(const char* path) {
    if (!kdump_initialized || !path) return;
    
    /* Write crash dump buffer to file via VFS */
    /* This is a simplified implementation - uses VFS to write the dump */
    serial_printf("[KDUMP] Writing crash dump to %s...\n", path);
    
    /* TODO: Implement actual disk write using VFS */
    /* kdump_buffer contains the crash data */
}

/* Register SysRQ handler */
void kdump_register_sysrq(void) {
    kdump_sysrq_registered = 1;
    LOG_INFO("[KDUMP] SysRQ handlers registered");
}

/* Handle SysRQ magic key */
void kdump_handle_sysrq(char key) {
    if (!kdump_initialized) return;
    
    switch (key) {
        case SYSRQ_HELP:
            serial_puts(
                "SysRQ commands:\n"
                "  h - Show this help\n"
                "  c - Trigger kernel crash dump\n"
                "  l - Show lock information\n"
                "  p - Show CPU information\n"
                "  t - Show task list\n"
                "  m - Show memory information\n"
                "  r - Show registers\n"
                "  b - Reboot\n"
                "  o - Power off\n"
            );
            break;
        case SYSRQ_CRASH:
            kdump_trigger_crash("SysRQ crash request");
            break;
        case SYSRQ_LOCKS:
            serial_puts("--- Lock Information ---\n");
            for (int i = 0; i < kdump_lock_count; i++) {
                lock_track_t* lock = &kdump_locks[i];
                serial_printf("Lock %p: %s (held=%d)\n", lock->addr, lock->name, lock->held);
            }
            kdump_check_deadlocks();
            break;
        case SYSRQ_CPUINFO:
            serial_puts("--- CPU Information ---\n");
            {
                cpuid_regs_t regs;
                cpuid(0, &regs);
                serial_printf("CPU Vendor: %c%c%c\n",
                    (char)(regs.eax & 0xFF), (char)((regs.eax >> 8) & 0xFF),
                    (char)((regs.eax >> 16) & 0xFF));
            }
            break;
        case SYSRQ_TASKS:
            serial_puts("--- Task List ---\n");
            task_list_all();
            break;
        case SYSRQ_MEMINFO:
            serial_puts("--- Memory Information ---\n");
            serial_puts("Heap allocation: enabled\n");
            serial_puts("Page allocator: enabled\n");
            break;
        case SYSRQ_SHOWREG:
            serial_puts("--- Registers ---\n");
            {
                uint64_t rax, rsp, rip;
                __asm__ __volatile__("mov %%rax, %0\n\tmov %%rsp, %1\n\tmov %%rip, %2"
                    : "=r"(rax), "=r"(rsp), "=r"(rip) : : "memory");
                serial_printf("RAX: 0x%lx\nRSP: 0x%lx\nRIP: 0x%lx\n", rax, rsp, rip);
            }
            break;
        case SYSRQ_REBOOT:
            serial_puts("Rebooting...\n");
            __asm__ __volatile__("cli; hlt");
            break;
        case SYSRQ_POWEROFF:
            serial_puts("Powering off...\n");
            __asm__ __volatile__("cli; hlt");
            break;
        default:
            serial_printf("Unknown SysRQ key: '%c' (0x%02x)\n", key, key);
            break;
    }
}

/* Trigger crash dump */
void kdump_trigger_crash(const char* reason) {
    if (!kdump_initialized) return;
    
    crash_info_t* info = &kdump_crash_info;
    strncpy(info->reason, reason ? reason : "unknown", sizeof(info->reason) - 1);
    
    kdump_capture(KDUMP_ALL);
    kdump_write_serial();
    
    LOG_FATAL("[KDUMP] Crash triggered: %s", reason);
}

/* Get crash dump status */
const char* kdump_get_status(void) {
    return kdump_initialized ? "initialized" : "not initialized";
}

/* Get crash count */
int kdump_get_crash_count(void) {
    return kdump_crash_count;
}

/* Get crash info */
crash_info_t* kdump_get_crash_info(void) {
    return &kdump_crash_info;
}

/* Track lock acquisition */
void kdump_track_lock(void* lock_addr, const char* name, const char* file, int line) {
    if (kdump_lock_count >= MAX_LOCKS) return;
    
    lock_track_t* lock = &kdump_locks[kdump_lock_count];
    lock->addr = lock_addr;
    strncpy(lock->name, name ? name : "unknown", sizeof(lock->name) - 1);
    strncpy(lock->file, file ? file : "unknown", sizeof(lock->file) - 1);
    lock->line = line;
    lock->held = 1;
    
    kdump_lock_count++;
}

/* Track lock release */
void kdump_track_lock_release(void* lock_addr) {
    for (int i = 0; i < kdump_lock_count; i++) {
        if (kdump_locks[i].addr == lock_addr) {
            kdump_locks[i].held = 0;
            break;
        }
    }
}

/* Check for deadlocks */
void kdump_check_deadlocks(void) {
    /* Simple deadlock detection: check if any locks are held */
    int held_count = 0;
    for (int i = 0; i < kdump_lock_count; i++) {
        if (kdump_locks[i].held) held_count++;
    }
    
    if (held_count > 0) {
        serial_printf("[KDUMP] Warning: %d locks currently held\n", held_count);
    }
}

/* Per-CPU profiling init */
void kdump_profiler_init(void) {
    kdump_profile_enabled = 1;
    kdump_profile_index = 0;
    memset(kdump_profile_pc, 0, sizeof(kdump_profile_pc));
}

/* Per-CPU profiling sample */
void kdump_profiler_sample(void) {
    if (!kdump_profile_enabled) return;
    
    uint64_t pc;
    __asm__ __volatile__("lea 1b(%%rip), %0" : "=r"(pc) : : "memory");
    
    kdump_profile_pc[kdump_profile_index % PROFILE_SAMPLES] = pc;
    kdump_profile_index++;
}

/* Per-CPU profiling dump */
void kdump_profiler_dump(void) {
    serial_puts("--- CPU Profiling ---\n");
    int count = (kdump_profile_index < PROFILE_SAMPLES) ? kdump_profile_index : PROFILE_SAMPLES;
    for (int i = 0; i < count; i++) {
        serial_printf("Sample %d: 0x%lx\n", i, kdump_profile_pc[i]);
    }
}

/* Panic handler wrapper */
void kdump_panic(const char* msg, const char* file, int line) {
    if (kdump_initialized) {
        crash_info_t* info = &kdump_crash_info;
        strncpy(info->reason, msg ? msg : "panic", sizeof(info->reason) - 1);
        kdump_capture(KDUMP_ALL);
        kdump_write_serial();
    }
}
