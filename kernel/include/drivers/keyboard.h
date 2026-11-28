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

/* Poll hook: a secondary input source (currently USB HID) registers a function
 * that refills the shared key ring. It is called from keyboard_available(), so
 * shells that spin on keyboard_getchar_nb() pick up injected keys without a
 * separate task. Pass NULL to unregister. */
typedef void (*keyboard_poll_fn_t)(void);
void keyboard_set_poll_hook(keyboard_poll_fn_t hook);

/* Inject a translated character into the shared key ring. Safe to call with
 * interrupts enabled; the ring update runs with interrupts disabled. */
void keyboard_inject_char(char ch);

#endif
