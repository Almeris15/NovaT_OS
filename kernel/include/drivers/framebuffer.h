#ifndef FRAMEBUFFER_H
#define FRAMEBUFFER_H

#include <stdint.h>
#include <stddef.h>

/* Framebuffer info passed from bootloader */
typedef struct {
    uint32_t* base;         /* Physical address of framebuffer */
    uint32_t width;         /* Width in pixels */
    uint32_t height;        /* Height in pixels */
    uint32_t pitch;         /* Bytes per scanline */
    uint8_t bpp;            /* Bits per pixel (32) */
} framebuffer_info_t;

/* RGB Color */
typedef uint32_t color_t;

/* Color definitions (0xRRGGBB format) */
#define COLOR_BLACK       0x000000
#define COLOR_BLUE        0x0000AA
#define COLOR_GREEN       0x00AA00
#define COLOR_CYAN        0x00AAAA
#define COLOR_RED         0xAA0000
#define COLOR_MAGENTA     0xAA00AA
#define COLOR_BROWN       0xAA5500
#define COLOR_LIGHTGRAY   0xAAAAAA
#define COLOR_DARKGRAY    0x555555
#define COLOR_LIGHTBLUE   0x5555FF
#define COLOR_LIGHTGREEN  0x55FF55
#define COLOR_LIGHTCYAN   0x55FFFF
#define COLOR_LIGHTRED    0xFF5555
#define COLOR_LIGHTMAG    0xFF55FF
#define COLOR_YELLOW      0xFFFF55
#define COLOR_WHITE       0xFFFFFF

/* Framebuffer API */
void framebuffer_init(framebuffer_info_t* info);
void framebuffer_clear(color_t color);
void framebuffer_putpixel(uint32_t x, uint32_t y, color_t color);
void framebuffer_putchar(uint8_t c, uint32_t x, uint32_t y, color_t fg, color_t bg);
void framebuffer_write_string(const char* str, uint32_t x, uint32_t y, color_t fg, color_t bg);
int framebuffer_write(const void* buf, uint32_t sz, uint32_t w, uint32_t h, uint32_t p, uint32_t bpp);
void framebuffer_scroll_up(uint32_t lines);

/* Write a pixel and read it back to prove the handoff mapping works. Returns 1
 * on success. The original pixel is restored. */
int framebuffer_self_test(void);

/* Text console emulation */
void fb_console_init(void);
void fb_console_clear(void);
void fb_console_putchar(uint8_t c);
void fb_console_write(const char* str);
void fb_console_set_color(color_t fg, color_t bg);
void fb_console_get_cursor(uint32_t* x, uint32_t* y);

/* Get framebuffer info */
framebuffer_info_t* framebuffer_get_info(void);

#endif
