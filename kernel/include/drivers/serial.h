#ifndef _SERIAL_H
#define _SERIAL_H

#include <stdint.h>

/* COM1 port */
#define COM1 0x3F8

/* Initialize serial port */
void serial_init(void);

/* Write a character to serial */
void serial_putc(char c);

/* Write a string to serial */
void serial_puts(const char* str);

/* Printf-style output to serial */
void serial_printf(const char* fmt, ...);

/* Check if serial is ready for writing */
int serial_can_write(void);

#endif
