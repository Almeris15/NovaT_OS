#ifndef CONSOLE_H
#define CONSOLE_H

#include <stdint.h>
#include <stddef.h>

/* VGA Colors */
#define VGA_BLACK       0x0
#define VGA_BLUE        0x1
#define VGA_GREEN       0x2
#define VGA_CYAN        0x3
#define VGA_RED         0x4
#define VGA_MAGENTA     0x5
#define VGA_BROWN       0x6
#define VGA_LIGHTGRAY   0x7
#define VGA_DARKGRAY    0x8
#define VGA_LIGHTBLUE   0x9
#define VGA_LIGHTGREEN  0xA
#define VGA_LIGHTCYAN   0xB
#define VGA_LIGHTRED    0xC
#define VGA_LIGHTMAG    0xD
#define VGA_LIGHTMAGENTA VGA_LIGHTMAG
#define VGA_YELLOW      0xE
#define VGA_WHITE       0xF

/* Console API */
void console_init(void);
void console_clear(void);
void console_write(const char* str);
void console_write_n(const char* str, size_t n);
typedef void (*console_output_hook_t)(char ch, void* context);
void console_set_output_hook(void* owner, console_output_hook_t hook,
                             void* context);
void console_clear_output_hook(void* owner);
int console_output_hook_active(void);
void console_putchar(char c);
void console_set_color(uint8_t fg, uint8_t bg);
void console_set_cursor(uint8_t x, uint8_t y);
void console_get_cursor(uint8_t* x, uint8_t* y);
void console_write_char_at(uint8_t x, uint8_t y, char c, uint8_t fg, uint8_t bg);
void console_printf(const char* fmt, ...);

/* Mark framebuffer console as available (called by framebuffer_init) */
void console_set_fb_available(int available);

#endif
