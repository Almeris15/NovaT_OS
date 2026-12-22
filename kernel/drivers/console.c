#include <stdint.h>
#include <stddef.h>
#include <lib/string.h>
#include <drivers/framebuffer.h>
#include <drivers/console.h>
#include <drivers/serial.h>
#include <task/task.h>

/* Use framebuffer mode instead of legacy VGA text mode */
#define USE_FRAMEBUFFER 1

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

static void* output_hook_owner;
static console_output_hook_t output_hook;
static void* output_hook_context;

void console_set_output_hook(void* owner, console_output_hook_t hook,
                             void* context) {
    output_hook_owner = owner;
    output_hook = hook;
    output_hook_context = context;
}

void console_clear_output_hook(void* owner) {
    if (output_hook_owner == owner) {
        output_hook_owner = NULL;
        output_hook = NULL;
        output_hook_context = NULL;
    }
}

int console_output_hook_active(void) {
    return output_hook && output_hook_owner == task_current();
}

static int console_hook_char(char ch) {
    if (!console_output_hook_active()) return 0;
    output_hook(ch, output_hook_context);
    return 1;
}

#if !USE_FRAMEBUFFER
/* Legacy VGA Text Mode Constants (deprecated) */
#define VGA_BASE        0xB8000
#define VGA_COLS        80
#define VGA_ROWS        25
#define VGA_SIZE        (VGA_COLS * VGA_ROWS)
#endif

/* Framebuffer availability - set to 1 by framebuffer_init() */
static int fb_console_available = 0;

/* VGA console state (fallback when framebuffer not available) */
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
#endif

/* Mark framebuffer console as available (called by framebuffer_init) */
void console_set_fb_available(int available) {
    fb_console_available = available;
}

/* Forward declarations for VGA fallback functions (used when USE_FRAMEBUFFER=1
 * but framebuffer is not available from bootloader) */
#if USE_FRAMEBUFFER
static void console_clear_vga(void);
static void console_putchar_vga(char c);
static void console_set_cursor_vga(uint8_t x, uint8_t y);
static void console_get_cursor_vga(uint8_t* x, uint8_t* y);
static void console_write_char_at_vga(uint8_t x, uint8_t y, char c, uint8_t fg, uint8_t bg);
#endif

/* Clear screen */
void console_clear(void) {
#if USE_FRAMEBUFFER
    if (fb_console_available) {
        fb_console_clear();
    } else {
        /* Fall back to VGA if compiled but not initialized */
        console_clear_vga();
    }
#else
    console_clear_vga();
#endif
}

/* Initialize console */
void console_init(void) {
#if USE_FRAMEBUFFER
    if (fb_console_available) {
        fb_console_init();
    } else {
        console_clear_vga();
    }
#else
    console_clear_vga();
#endif
}

/* Put a character at current cursor position */
void console_putchar(char c) {
    if (console_hook_char(c)) return;
#if USE_FRAMEBUFFER
    if (fb_console_available) {
        fb_console_putchar((uint8_t)c);
    } else {
        console_putchar_vga(c);
    }
#else
    console_putchar_vga(c);
#endif
}

/* Write a string */
void console_write(const char* str) {
    if (!str) return;

    for (size_t i = 0; str[i] != '\0'; i++) {
        char c = str[i];
        console_putchar(c);
        if (console_output_hook_active()) continue;
        /* Always mirror console output to serial for headless debugging */
        if (c == '\n') serial_putc('\r');
        serial_putc(c);
    }
}

/* Write string with length */
void console_write_n(const char* str, size_t n) {
    for (size_t i = 0; i < n && str[i] != '\0'; i++) {
        char c = str[i];
        console_putchar(c);
        if (console_output_hook_active()) continue;
        if (c == '\n') serial_putc('\r');
        serial_putc(c);
    }
}

/* Set foreground color */
void console_set_color(uint8_t fg, uint8_t bg) {
#if USE_FRAMEBUFFER
    console_fg_vga = fg;
    console_bg_vga = bg;
    if (fb_console_available) {
        fb_console_set_color(vga_to_fb_color[fg & 0xF], vga_to_fb_color[bg & 0xF]);
    }
#else
    console.fg_color = fg;
    console.bg_color = bg;
#endif
}

/* Set cursor position */
void console_set_cursor(uint8_t x, uint8_t y) {
#if USE_FRAMEBUFFER
    if (fb_console_available) {
        /* Framebuffer manages cursor internally */
        (void)x;
        (void)y;
    } else {
        console_set_cursor_vga(x, y);
    }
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
    if (fb_console_available) {
        uint32_t cx, cy;
        fb_console_get_cursor(&cx, &cy);
        if (x) *x = (uint8_t)cx;
        if (y) *y = (uint8_t)cy;
    } else {
        console_get_cursor_vga(x, y);
    }
#else
    *x = console.cursor.x;
    *y = console.cursor.y;
#endif
}

/* Write character at position with color */
void console_write_char_at(uint8_t x, uint8_t y, char c, uint8_t fg, uint8_t bg) {
#if USE_FRAMEBUFFER
    if (fb_console_available) {
        framebuffer_putchar(c, x * 8, y * 16, vga_to_fb_color[fg & 0xF], vga_to_fb_color[bg & 0xF]);
    } else {
        console_write_char_at_vga(x, y, c, fg, bg);
    }
#else
    if (x < VGA_COLS && y < VGA_ROWS) {
        size_t idx = pos(x, y);
        console.buffer[idx] = vga_entry(c, vga_color(fg, bg));
    }
#endif
}

/* Simple printf-like function for debugging */
#include <stdarg.h>

/* console_printf used to write its literal text straight to the VGA/framebuffer
 * cell, so format strings never reached the serial log while %s/%u arguments
 * did. Route every character through the same mirroring path as console_write()
 * so headless logs and gates see complete lines. */
static void console_printf_char(char c) {
    console_putchar(c);
    if (console_output_hook_active()) return;
    if (c == '\n') serial_putc('\r');
    serial_putc(c);
}

static void console_printf_pad(char c, int count) {
    for (int i = 0; i < count; i++) console_printf_char(c);
}

/* Render an unsigned value most-significant digit first. Returns the number of
 * digits written (never more than out_size - 1). */
static int console_format_uint(char* out, int out_size, uint64_t value,
                               unsigned base, int uppercase, int min_digits) {
    const char* alphabet = uppercase ? "0123456789ABCDEF" : "0123456789abcdef";
    char reversed[24];
    int n = 0;
    if (value == 0) {
        reversed[n++] = '0';
        value = 0;
    }
    while (value > 0 && n < (int)sizeof(reversed)) {
        reversed[n++] = alphabet[value % base];
        value /= base;
    }
    while (n < min_digits && n < (int)sizeof(reversed)) {
        reversed[n++] = '0';
    }
    if (n > out_size - 1) n = out_size - 1;
    for (int i = 0; i < n; i++) {
        out[i] = reversed[n - 1 - i];
    }
    out[n] = '\0';
    return n;
}

static void console_emit_number(const char* prefix, int prefix_len,
                                const char* digits, int digit_len,
                                int width, int zero_pad, int left_align) {
    int total = prefix_len + digit_len;
    int pad = width > total ? width - total : 0;
    for (int i = 0; i < prefix_len; i++) console_printf_char(prefix[i]);
    if (!left_align) console_printf_pad(zero_pad ? '0' : ' ', pad);
    for (int i = 0; i < digit_len; i++) console_printf_char(digits[i]);
    if (left_align) console_printf_pad(' ', pad);
}

/* Minimal printf: flags (-0+ #), width, .precision, and the l/ll/z/j/t length
 * modifiers that pass 64-bit integers. Floating point is intentionally absent;
 * callers format fixed-point values with integer arithmetic instead. */
void console_printf(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);

    for (const char* p = fmt; *p; p++) {
        if (*p != '%') {
            console_printf_char(*p);
            continue;
        }

        p++;
        if (*p == '%') {
            console_printf_char('%');
            continue;
        }
        if (!*p) {
            console_printf_char('%');
            break;
        }

        int left_align = 0;
        int zero_pad = 0;
        int plus_sign = 0;
        int space_sign = 0;
        int alt_form = 0;
        for (;; p++) {
            if (*p == '-') left_align = 1;
            else if (*p == '0') zero_pad = 1;
            else if (*p == '+') plus_sign = 1;
            else if (*p == ' ') space_sign = 1;
            else if (*p == '#') alt_form = 1;
            else break;
        }

        int width = 0;
        while (*p >= '0' && *p <= '9') {
            if (width < 256) width = width * 10 + (*p - '0');
            p++;
        }

        int precision = -1;
        if (*p == '.') {
            p++;
            precision = 0;
            while (*p >= '0' && *p <= '9') {
                if (precision < 256) precision = precision * 10 + (*p - '0');
                p++;
            }
        }

        int long_arg = 0;
        for (;; p++) {
            if (*p == 'l') long_arg = 1;
            else if (*p == 'h') { /* promoted to int, already 32-bit */ }
            else if (*p == 'z' || *p == 'j' || *p == 't') long_arg = 1;
            else break;
        }

        char conv = *p;
        char digits[24];
        int digit_len = 0;
        char prefix[3];
        int prefix_len = 0;
        int min_digits = precision > 0 ? precision : 0;

        switch (conv) {
            case 'd':
            case 'i': {
                int64_t value = long_arg ? va_arg(args, int64_t)
                                         : (int64_t)va_arg(args, int);
                int negative = value < 0;
                uint64_t magnitude = negative
                    ? (uint64_t)(-(value + 1)) + 1
                    : (uint64_t)value;
                if (negative) prefix[prefix_len++] = '-';
                else if (plus_sign) prefix[prefix_len++] = '+';
                else if (space_sign) prefix[prefix_len++] = ' ';
                digit_len = console_format_uint(digits, (int)sizeof(digits),
                                                magnitude, 10, 0, min_digits);
                console_emit_number(prefix, prefix_len, digits, digit_len,
                                    width, zero_pad, left_align);
                break;
            }
            case 'u': {
                uint64_t value = long_arg ? va_arg(args, uint64_t)
                                          : (uint64_t)va_arg(args, uint32_t);
                digit_len = console_format_uint(digits, (int)sizeof(digits),
                                                value, 10, 0, min_digits);
                console_emit_number(prefix, 0, digits, digit_len,
                                    width, zero_pad, left_align);
                break;
            }
            case 'o': {
                uint64_t value = long_arg ? va_arg(args, uint64_t)
                                          : (uint64_t)va_arg(args, uint32_t);
                if (alt_form) prefix[prefix_len++] = '0';
                digit_len = console_format_uint(digits, (int)sizeof(digits),
                                                value, 8, 0, min_digits);
                console_emit_number(prefix, prefix_len, digits, digit_len,
                                    width, zero_pad, left_align);
                break;
            }
            case 'x':
            case 'X': {
                /* 64-bit by design so pointers print in full. A width or
                 * precision selects standard digit-only output, which keeps
                 * `%02x` usable for byte dumps. */
                uint64_t value = va_arg(args, uint64_t);
                int uppercase = (conv == 'X');
                if (alt_form || (width == 0 && precision < 0)) {
                    prefix[prefix_len++] = '0';
                    prefix[prefix_len++] = uppercase ? 'X' : 'x';
                }
                digit_len = console_format_uint(digits, (int)sizeof(digits),
                                                value, 16, uppercase, min_digits);
                console_emit_number(prefix, prefix_len, digits, digit_len,
                                    width, zero_pad, left_align);
                break;
            }
            case 'p': {
                uint64_t value = va_arg(args, uint64_t);
                prefix[prefix_len++] = '0';
                prefix[prefix_len++] = 'x';
                digit_len = console_format_uint(digits, (int)sizeof(digits),
                                                value, 16, 0, min_digits);
                console_emit_number(prefix, prefix_len, digits, digit_len,
                                    width, zero_pad, left_align);
                break;
            }
            case 's': {
                const char* str = va_arg(args, const char*);
                if (!str) str = "(null)";
                int len = 0;
                while (str[len] && (precision < 0 || len < precision)) len++;
                int pad = width > len ? width - len : 0;
                if (!left_align) console_printf_pad(' ', pad);
                for (int i = 0; i < len; i++) console_printf_char(str[i]);
                if (left_align) console_printf_pad(' ', pad);
                break;
            }
            case 'c': {
                int ch = va_arg(args, int);
                int pad = width > 1 ? width - 1 : 0;
                if (!left_align) console_printf_pad(' ', pad);
                console_printf_char((char)ch);
                if (left_align) console_printf_pad(' ', pad);
                break;
            }
            case '%':
                console_printf_char('%');
                break;
            default:
                console_printf_char('%');
                if (conv) console_printf_char(conv);
                break;
        }
    }

    va_end(args);
}

/* ============================================================
 * VGA fallback functions (compiled in always, used when
 * framebuffer is not available even if USE_FRAMEBUFFER=1)
 * ============================================================*/

#if USE_FRAMEBUFFER
/* VGA fallback implementations when USE_FRAMEBUFFER=1 but fb not available */
#define VGA_BASE        0xB8000
#define VGA_COLS        80
#define VGA_ROWS        25
#define VGA_SIZE        (VGA_COLS * VGA_ROWS)
#define VGA_BLACK       0x0
#define VGA_LIGHTGRAY   0x7

static inline uint8_t vga_color_fb(uint8_t fg, uint8_t bg) {
    return fg | (bg << 4);
}
static inline uint16_t vga_entry_fb(char c, uint8_t color) {
    return (uint16_t)c | ((uint16_t)color << 8);
}
static inline size_t pos_fb(uint8_t x, uint8_t y) {
    return y * VGA_COLS + x;
}

static volatile uint16_t* vga_buffer = (volatile uint16_t*)VGA_BASE;
static uint8_t vga_cursor_x = 0;
static uint8_t vga_cursor_y = 0;
static uint8_t vga_fg = VGA_LIGHTGRAY;
static uint8_t vga_bg = VGA_BLACK;

static void console_clear_vga(void) {
    uint8_t color = vga_color_fb(vga_fg, vga_bg);
    for (size_t i = 0; i < VGA_SIZE; i++) {
        vga_buffer[i] = vga_entry_fb(' ', color);
    }
    vga_cursor_x = 0;
    vga_cursor_y = 0;
}

static void console_putchar_vga(char c) {
    uint8_t color = vga_color_fb(vga_fg, vga_bg);

    if (c == '\n') {
        vga_cursor_x = 0;
        vga_cursor_y++;
    } else if (c == '\r') {
        vga_cursor_x = 0;
    } else if (c == '\b') {
        if (vga_cursor_x > 0) {
            vga_cursor_x--;
        } else if (vga_cursor_y > 0) {
            vga_cursor_y--;
            vga_cursor_x = VGA_COLS - 1;
        } else {
            return;
        }
        vga_buffer[pos_fb(vga_cursor_x, vga_cursor_y)] = vga_entry_fb(' ', color);
    } else if (c == '\t') {
        vga_cursor_x += 4;
        if (vga_cursor_x >= VGA_COLS) {
            vga_cursor_x = 0;
            vga_cursor_y++;
        }
    } else {
        size_t idx = pos_fb(vga_cursor_x, vga_cursor_y);
        vga_buffer[idx] = vga_entry_fb(c, color);
        vga_cursor_x++;
    }

    if (vga_cursor_x >= VGA_COLS) {
        vga_cursor_x = 0;
        vga_cursor_y++;
    }

    if (vga_cursor_y >= VGA_ROWS) {
        /* Scroll up */
        for (size_t i = 0; i < (VGA_ROWS - 1) * VGA_COLS; i++) {
            vga_buffer[i] = vga_buffer[i + VGA_COLS];
        }
        for (size_t i = (VGA_ROWS - 1) * VGA_COLS; i < VGA_SIZE; i++) {
            vga_buffer[i] = vga_entry_fb(' ', color);
        }
        vga_cursor_y = VGA_ROWS - 1;
    }
}

static void console_set_cursor_vga(uint8_t x, uint8_t y) {
    if (x < VGA_COLS && y < VGA_ROWS) {
        vga_cursor_x = x;
        vga_cursor_y = y;
    }
}

static void console_get_cursor_vga(uint8_t* x, uint8_t* y) {
    if (x) *x = vga_cursor_x;
    if (y) *y = vga_cursor_y;
}

static void console_write_char_at_vga(uint8_t x, uint8_t y, char c, uint8_t fg, uint8_t bg) {
    if (x < VGA_COLS && y < VGA_ROWS) {
        size_t idx = pos_fb(x, y);
        vga_buffer[idx] = vga_entry_fb(c, vga_color_fb(fg, bg));
    }
}
#endif /* USE_FRAMEBUFFER */
