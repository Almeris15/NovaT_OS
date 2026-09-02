#include <stdint.h>
#include "timer.h"
#include "console.h"
#include "task.h"
#include "serial.h"
#include "debug.h"

/* Timer state */
static volatile uint64_t ticks = 0;
static volatile uint32_t seconds = 0;

/* Forward declare scheduler hook */
#include "task.h"

/* PIT (Programmable Interval Timer) Constants */
#define PIT_CHANNEL0        0x40
#define PIT_COMMAND         0x43
#define PIT_FREQUENCY       1193182  /* PIT oscillator frequency */
#define PIT_DIVISOR         11932    /* ~100 Hz = 100 ticks/sec */

/* I/O Port helpers */
static inline void outb(uint16_t port, uint8_t value) {
    __asm__ __volatile__("outb %0, %1" : : "a" (value), "Nd" (port));
}

static inline uint8_t inb(uint16_t port) {
    uint8_t value;
    __asm__ __volatile__("inb %1, %0" : "=a" (value) : "Nd" (port));
    return value;
}

/* IRQ0 (Timer) handler */
uint64_t timer_handler(void* frame_ptr __attribute__((unused))) {
    static volatile uint32_t call_count = 0;
    call_count++;
    outb(0x20, 0x20);  /* Send EOI to PIC master */
    ticks++;
    if (ticks % 100 == 0) {
        seconds++;
    }
    /* Emit a light heartbeat every 100 ticks (~1s) to verify timer IRQs
     * when runtime debug level is set to LOG_DEBUG or more verbose. */
    if ((ticks % 100) == 0) {
        if (debug_get_level() <= LOG_DEBUG) {
            serial_printf("[timer] heartbeat ticks=%lu seconds=%u\n", (unsigned long)ticks, (unsigned)seconds);
        }
        /* Also emit a minimal COM1 breadcrumb so we observe IRQs even if
         * higher-level serial formatting is unreliable. */
        __asm__ __volatile__("mov $0x3F8, %%dx; mov $'H', %%al; out %%al, %%dx" ::: "dx", "al");
    }
    /* Minimal handler: avoid printing every tick to keep serial usable */
    /* Don't call scheduler until tasks are initialized */
    return 0;
}

/* Initialize PIT timer for ~100 Hz interrupt rate */
void timer_init(void) {
    /* Send command to PIT: channel 0, lobyte/hibyte, mode 2 (rate generator), binary */
    outb(PIT_COMMAND, 0x34);
    
    /* Send divisor (low byte, then high byte) */
    outb(PIT_CHANNEL0, (uint8_t)(PIT_DIVISOR & 0xFF));
    outb(PIT_CHANNEL0, (uint8_t)((PIT_DIVISOR >> 8) & 0xFF));
    
    /* Enable IRQ0 at the PIC (Programmable Interrupt Controller) */
    /* This is simple masking: clear bit 0 in IMR (Interrupt Mask Register) */
    uint8_t imr = inb(0x21);
    imr &= ~0x01;  /* Clear bit 0 for IRQ0 */
    outb(0x21, imr);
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
    
    /* Simple number-to-string conversion */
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
