#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <drivers/framebuffer.h>
#include <drivers/serial.h>

/* Use framebuffer mode instead of legacy VGA text mode */
#define USE_FRAMEBUFFER 0

#if !USE_FRAMEBUFFER
/* Legacy VGA Text Mode Constants (deprecated) */
#define VGA_BASE        0xB8000
#define VGA_COLS        80
#define VGA_ROWS        25
#define VGA_SIZE        (VGA_COLS * VGA_ROWS)
#endif

#if USE_FRAMEBUFFER
/* Color mapping for framebuffer */
static const color_t vga_to_fb_color[] = {
    [0x0] = COLOR_BLACK,
    [0x1] = COLOR_BLUE,
    [0x2] = COLOR_GREEN,
    [0x3] = COLOR_CYAN,
    [0x4] = COLOR_RED,
    [0x5] = COLOR_MAGENTA,
    [0x6] = COLOR_BROWN,
    [0x7] = COLOR_LIGHTGRAY,
    [0x8] = COLOR_DARKGRAY,
    [0x9] = COLOR_LIGHTBLUE,
    [0xA] = COLOR_LIGHTGREEN,
    [0xB] = COLOR_LIGHTCYAN,
    [0xC] = COLOR_LIGHTRED,
    [0xD] = COLOR_LIGHTMAG,
    [0xE] = COLOR_YELLOW,
    [0xF] = COLOR_WHITE
};
#endif

#if !USE_FRAMEBUFFER
/* Legacy VGA Color Codes (deprecated) */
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
#define VGA_YELLOW      0xE
#define VGA_WHITE       0xF

/* Cursor Position */
typedef struct {
    uint8_t x;
    uint8_t y;
} cursor_t;

/* Console State */
typedef struct {
    volatile uint16_t* buffer;
    cursor_t cursor;
    uint8_t fg_color;
    uint8_t bg_color;
} console_t;

static console_t console = {
    .buffer = (volatile uint16_t*)VGA_BASE,
    .cursor = {.x = 0, .y = 0},
    .fg_color = VGA_LIGHTGRAY,
    .bg_color = VGA_BLACK
};
#else
/* Modern framebuffer console - no legacy VGA state needed */
static uint8_t console_fg_vga = 0x7;  /* VGA color code for compatibility */
static uint8_t console_bg_vga = 0x0;
#endif

#if !USE_FRAMEBUFFER
/* Helper: Create a VGA attribute byte */
static inline uint8_t vga_color(uint8_t fg, uint8_t bg) {
    return fg | (bg << 4);
}

/* Helper: Create a VGA entry (char + attribute) */
static inline uint16_t vga_entry(char c, uint8_t color) {
    return (uint16_t)c | ((uint16_t)color << 8);
}

/* Get linear position from x, y */
static inline size_t pos(uint8_t x, uint8_t y) {
    return y * VGA_COLS + x;
}

/* Update hardware cursor position via CRTC ports */
static void update_cursor(void) {
    size_t linear_pos = pos(console.cursor.x, console.cursor.y);
    
    /* Set high byte of cursor position */
    __asm__ __volatile__(
        "mov $0x0E, %%al; mov $0x3D4, %%dx; out %%al, %%dx;"
        "mov %0, %%al; mov $0x3D5, %%dx; out %%al, %%dx;"
        : : "r" ((uint8_t)(linear_pos >> 8)) : "al", "dx"
    );
    
    /* Set low byte of cursor position */
    __asm__ __volatile__(
        "mov $0x0F, %%al; mov $0x3D4, %%dx; out %%al, %%dx;"
        "mov %0, %%al; mov $0x3D5, %%dx; out %%al, %%dx;"
        : : "r" ((uint8_t)(linear_pos & 0xFF)) : "al", "dx"
    );
}

/* Scroll screen up by one line */
static void scroll_up(void) {
    /* Copy lines 1-24 to 0-23 */
    for (size_t i = 0; i < (VGA_ROWS - 1) * VGA_COLS; i++) {
        console.buffer[i] = console.buffer[i + VGA_COLS];
    }
    
    /* Clear bottom line */
    uint8_t color = vga_color(console.fg_color, console.bg_color);
    for (size_t i = (VGA_ROWS - 1) * VGA_COLS; i < VGA_SIZE; i++) {
        console.buffer[i] = vga_entry(' ', color);
    }
    
    /* Don't increment cursor.y, as we scrolled */
}

/* Put a character at current cursor position - Legacy VGA */
void console_putchar_vga(char c) {
    uint8_t color = vga_color(console.fg_color, console.bg_color);
    
    if (c == '\n') {
        console.cursor.x = 0;
        console.cursor.y++;
    } else if (c == '\r') {
        console.cursor.x = 0;
    } else if (c == '\b') {
        if (console.cursor.x > 0) {
            console.cursor.x--;
        } else if (console.cursor.y > 0) {
            console.cursor.y--;
            console.cursor.x = VGA_COLS - 1;
        } else {
            return;
        }
        console.buffer[pos(console.cursor.x, console.cursor.y)] = vga_entry(' ', color);
    } else if (c == '\t') {
        /* Tab = 4 spaces */
        console.cursor.x += 4;
        if (console.cursor.x >= VGA_COLS) {
            console.cursor.x = 0;
            console.cursor.y++;
        }
    } else {
        /* Printable character */
        size_t idx = pos(console.cursor.x, console.cursor.y);
        console.buffer[idx] = vga_entry(c, color);
        console.cursor.x++;
    }
    
    /* Handle end of line */
    if (console.cursor.x >= VGA_COLS) {
        console.cursor.x = 0;
        console.cursor.y++;
    }
    
    /* Handle end of screen */
    if (console.cursor.y >= VGA_ROWS) {
        scroll_up();
        console.cursor.y = VGA_ROWS - 1;
    }
    
    update_cursor();
}
#endif

/* Clear screen */
void console_clear(void) {
#if USE_FRAMEBUFFER
    fb_console_clear();
#else
    uint8_t color = vga_color(console.fg_color, console.bg_color);
    for (size_t i = 0; i < VGA_SIZE; i++) {
        console.buffer[i] = vga_entry(' ', color);
    }
    console.cursor.x = 0;
    console.cursor.y = 0;
    update_cursor();
#endif
}

/* Initialize console */
void console_init(void) {
#if USE_FRAMEBUFFER
    fb_console_init();
#else
    console_clear();
#endif
}

/* Put a character at current cursor position */
void console_putchar(char c) {
#if USE_FRAMEBUFFER
    fb_console_putchar(c);
#else
    console_putchar_vga(c);
#endif
}

/* Write a string */
void console_write(const char* str) {
#if USE_FRAMEBUFFER
    fb_console_write(str);
#else
    for (size_t i = 0; str[i] != '\0'; i++) {
        char c = str[i];
        console_putchar(c);
        /* Mirror VGA console output to serial for easier headless debugging */
        if (c == '\n') serial_putc('\r');
        serial_putc(c);
    }
#endif
}

/* Write string with length */
void console_write_n(const char* str, size_t n) {
    for (size_t i = 0; i < n && str[i] != '\0'; i++) {
        console_putchar(str[i]);
    }
}

/* Set foreground color */
void console_set_color(uint8_t fg, uint8_t bg) {
#if USE_FRAMEBUFFER
    console_fg_vga = fg;
    console_bg_vga = bg;
    fb_console_set_color(vga_to_fb_color[fg & 0xF], vga_to_fb_color[bg & 0xF]);
#else
    console.fg_color = fg;
    console.bg_color = bg;
#endif
}

/* Set cursor position */
void console_set_cursor(uint8_t x, uint8_t y) {
#if USE_FRAMEBUFFER
    /* Framebuffer manages cursor internally */
    (void)x;
    (void)y;
#else
    if (x < VGA_COLS && y < VGA_ROWS) {
        console.cursor.x = x;
        console.cursor.y = y;
        update_cursor();
    }
#endif
}

/* Get cursor position */
void console_get_cursor(uint8_t* x, uint8_t* y) {
#if USE_FRAMEBUFFER
    uint32_t cx, cy;
    fb_console_get_cursor(&cx, &cy);
    if (x) *x = (uint8_t)cx;
    if (y) *y = (uint8_t)cy;
#else
    *x = console.cursor.x;
    *y = console.cursor.y;
#endif
}

/* Write character at position with color */
void console_write_char_at(uint8_t x, uint8_t y, char c, uint8_t fg, uint8_t bg) {
#if USE_FRAMEBUFFER
    framebuffer_putchar(c, x * 8, y * 16, vga_to_fb_color[fg & 0xF], vga_to_fb_color[bg & 0xF]);
#else
    if (x < VGA_COLS && y < VGA_ROWS) {
        size_t idx = pos(x, y);
        console.buffer[idx] = vga_entry(c, vga_color(fg, bg));
    }
#endif
}

/* Simple printf-like function for debugging */
#include <stdarg.h>

void console_printf(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    
    for (const char* p = fmt; *p; p++) {
        if (*p == '%' && *(p + 1)) {
            p++;
            switch (*p) {
                case 'd': {
                    int value = va_arg(args, int);
                    if (value < 0) {
                        console_putchar('-');
                        value = -value;
                    }
                    char buf[16] = {0};
                    int idx = 0;
                    if (value == 0) {
                        buf[idx++] = '0';
                    } else {
                        while (value > 0) {
                            buf[idx++] = '0' + (value % 10);
                            value /= 10;
                        }
                    }
                    for (int i = idx - 1; i >= 0; i--) {
                        console_putchar(buf[i]);
                    }
                    break;
                }
                case 'u': {
                    uint32_t value = va_arg(args, uint32_t);
                    char buf[16] = {0};
                    int idx = 0;
                    if (value == 0) {
                        buf[idx++] = '0';
                    } else {
                        while (value > 0) {
                            buf[idx++] = '0' + (value % 10);
                            value /= 10;
                        }
                    }
                    for (int i = idx - 1; i >= 0; i--) {
                        console_putchar(buf[i]);
                    }
                    break;
                }
                case 'x': {
                    uint64_t value = va_arg(args, uint64_t);
                    const char hex[] = "0123456789abcdef";
                    char buf[20] = {0};
                    int idx = 0;
                    if (value == 0) {
                        console_write("0x0");
                    } else {
                        while (value > 0) {
                            buf[idx++] = hex[value & 0xF];
                            value >>= 4;
                        }
                        console_write("0x");
                        for (int i = idx - 1; i >= 0; i--) {
                            console_putchar(buf[i]);
                        }
                    }
                    break;
                }
                case 'X': {
                    uint64_t value = va_arg(args, uint64_t);
                    const char hex[] = "0123456789ABCDEF";
                    char buf[20] = {0};
                    int idx = 0;
                    if (value == 0) {
                        console_write("0x0");
                    } else {
                        while (value > 0) {
                            buf[idx++] = hex[value & 0xF];
                            value >>= 4;
                        }
                        console_write("0x");
                        for (int i = idx - 1; i >= 0; i--) {
                            console_putchar(buf[i]);
                        }
                    }
                    break;
                }
                case 's': {
                    const char* str = va_arg(args, const char*);
                    if (str) console_write(str);
                    break;
                }
                case 'c': {
                    int ch = va_arg(args, int);
                    console_putchar((char)ch);
                    break;
                }
                case '%': {
                    console_putchar('%');
                    break;
                }
                default:
                    console_putchar('%');
                    console_putchar(*p);
                    break;
            }
        } else {
            console_putchar(*p);
        }
    }
    
    va_end(args);
}
