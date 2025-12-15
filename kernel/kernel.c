#include <stddef.h>
#include <stdint.h>

static volatile uint16_t* const VGA = (uint16_t*)0xB8000;
static const size_t VGA_COLS = 80;
static const size_t VGA_ROWS = 25;

static inline uint8_t vga_color(uint8_t fg, uint8_t bg) { return fg | (bg << 4); }
static inline uint16_t vga_entry(char c, uint8_t color) { return (uint16_t)c | ((uint16_t)color << 8); }

static void clear_screen(uint8_t color) {
    for (size_t i = 0; i < VGA_COLS * VGA_ROWS; ++i) {
        VGA[i] = vga_entry(' ', color);
    }
}

static void write_str(size_t row, size_t col, const char* s, uint8_t color) {
    size_t idx = row * VGA_COLS + col;
    for (size_t i = 0; s[i] != '\0' && idx < VGA_COLS * VGA_ROWS; ++i, ++idx) {
        VGA[idx] = vga_entry(s[i], color);
    }
}

// Hybrid kernel scaffold: thin microkernel-like core with in-kernel services.
// Future modules: scheduler, IPC, VM, drivers, FS, etc.

void kmain(void) {
    uint8_t color = vga_color(7, 0); // light gray on black
    clear_screen(color);
    write_str(0, 0, "NovaT Hybrid Kernel: hello from kmain()", color);

    for (;;) {
        __asm__ __volatile__("hlt");
    }
}