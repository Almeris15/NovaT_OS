#include <stdint.h>
#include <drivers/timer.h>
#include <drivers/console.h>
#include <task/task.h>
#include <drivers/serial.h>
#include <lib/debug.h>
#include <fs/devfs.h>

/* Forward declaration for scheduler_tick */
uint64_t scheduler_tick(irq_frame_t* frame);

/* Timer state */
static volatile uint64_t ticks = 0;
static volatile uint32_t seconds = 0;
static volatile int source_lapic = 0;

/* PIT (Programmable Interval Timer) Constants */
#define PIT_CHANNEL0        0x40
#define PIT_COMMAND         0x43
#define PIT_FREQUENCY       1193182  /* PIT oscillator frequency */
#define PIT_DIVISOR         11932    /* ~100 Hz = 100 ticks/sec */

#define TIMER_HEARTBEAT_TICKS 1000   /* report every 10 s at 100 Hz */

/* I/O Port helpers */
static inline void outb(uint16_t port, uint8_t value) {
    __asm__ __volatile__("outb %0, %1" : : "a" (value), "Nd" (port));
}

/* IRQ0 / LAPIC timer handler - calls the scheduler for preemptive
 * multitasking. The PIC or local APIC EOI is sent by irq_dispatch() after
 * this returns, so both delivery paths share one tick routine. */
uint64_t timer_handler(void* frame_ptr) {
    ticks++;

    if ((ticks % 100) == 0) {
        seconds++;
    }

    if ((ticks % TIMER_HEARTBEAT_TICKS) == 0) {
        serial_printf("[timer] tick=%llu source=%s\n",
                      (unsigned long long)ticks,
                      source_lapic ? "LAPIC" : "PIT");
    }

    /* Collect timer entropy for /dev/random */
    devfs_collect_timer_entropy();
    /* Call scheduler tick if scheduler is running */
    return scheduler_tick((irq_frame_t*)frame_ptr);
}

/* Software `int $0x20` from sys_yield(): reschedule without advancing the
 * wall-clock tick counter, so `ticks`/`seconds` only reflect real timer
 * interrupt delivery. */
uint64_t timer_yield(void* frame_ptr) {
    return scheduler_tick((irq_frame_t*)frame_ptr);
}

/* Initialize PIT timer for ~100 Hz interrupt rate */
void timer_init(void) {
    /* Send command to PIT: channel 0, lobyte/hibyte, mode 2 (rate generator), binary */
    outb(PIT_COMMAND, 0x34);

    /* Send divisor (low byte, then high byte) */
    outb(PIT_CHANNEL0, (uint8_t)(PIT_DIVISOR & 0xFF));
    outb(PIT_CHANNEL0, (uint8_t)((PIT_DIVISOR >> 8) & 0xFF));

    source_lapic = 0;
    serial_printf("[timer] source=PIT rate=%d Hz\n", 100);
}

void timer_set_lapic_source(int enabled) {
    source_lapic = enabled ? 1 : 0;
    if (source_lapic) {
        serial_printf("[timer] source=LAPIC rate=%d Hz\n", 100);
    }
}

int timer_uses_lapic(void) {
    return source_lapic;
}

/* Get current ticks */
uint64_t timer_get_ticks(void) {
    return ticks;
}

/* Get current seconds */
uint32_t timer_get_seconds(void) {
    return seconds;
}

/* Sleep for milliseconds; if scheduler is running, block the task instead of busy-waiting */
void timer_sleep_ms(uint32_t ms) {
    task_t* t = task_current();
    if (t) {
        task_sleep_ms(ms);
        return;
    }

    /* Early boot fallback */
    uint64_t target = ticks + (ms * 100 / 1000);
    while (ticks < target) {
        __asm__ __volatile__("hlt");
    }
}

/* Display uptime */
void timer_print_uptime(void) {
    console_set_color(VGA_LIGHTCYAN, VGA_BLACK);
    console_write("Uptime: ");
    console_set_color(VGA_LIGHTGREEN, VGA_BLACK);

    if (seconds < 60) {
        char buf[32];
        int len = 0;
        uint32_t val = seconds;

        if (val == 0) {
            console_write("0s");
        } else {
            uint32_t divisor = 1000000000;
            int started = 0;
            while (divisor >= 1) {
                uint32_t digit = val / divisor;
                if (digit > 0 || started) {
                    buf[len++] = '0' + digit;
                    started = 1;
                }
                val %= divisor;
                divisor /= 10;
            }
            buf[len] = '\0';
            console_write(buf);
            console_write("s");
        }
    }

    console_write("\n");
}
