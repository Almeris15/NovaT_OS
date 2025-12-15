#ifndef _KEYBOARD_H
#define _KEYBOARD_H

#include <stdint.h>

/* Initialize PS/2 keyboard driver */
void keyboard_init(void);

/* IRQ1 handler (called by IDT) */
uint64_t keyboard_handler(void* frame);

/* Check if key is available in buffer */
uint8_t keyboard_available(void);

/* Get next key (blocking - waits for input) */
char keyboard_getchar(void);

/* Get next key (non-blocking - returns 0 if no input) */
char keyboard_getchar_nb(void);

#endif
