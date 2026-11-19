#ifndef TIMER_H
#define TIMER_H

#include <stdint.h>

/* Timer API */
void timer_init(void);
uint64_t timer_handler(void* frame);
uint64_t timer_yield(void* frame);
uint64_t timer_get_ticks(void);
uint32_t timer_get_seconds(void);
void timer_sleep_ms(uint32_t ms);
void timer_print_uptime(void);

/* Select the tick source reported in diagnostics. The LAPIC timer and the
 * PIT share timer_handler(); only the EOI path differs. */
void timer_set_lapic_source(int enabled);
int timer_uses_lapic(void);

#endif
