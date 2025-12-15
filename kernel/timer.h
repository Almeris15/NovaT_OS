#ifndef TIMER_H
#define TIMER_H

#include <stdint.h>

/* Timer API */
void timer_init(void);
uint64_t timer_handler(void* frame);
uint64_t timer_get_ticks(void);
uint32_t timer_get_seconds(void);
void timer_sleep_ms(uint32_t ms);
void timer_print_uptime(void);

#endif
