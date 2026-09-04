#include <drivers/serial.h>
#include <stdarg.h>

static inline void outb(uint16_t port, uint8_t value) {
    __asm__ __volatile__("outb %0, %1" : : "a"(value), "Nd"(port));
}

static inline uint8_t inb(uint16_t port) {
    uint8_t value;
    __asm__ __volatile__("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

void serial_init(void) {
    outb(COM1 + 1, 0x00);    // Disable interrupts
    outb(COM1 + 3, 0x80);    // Enable DLAB (set baud rate divisor)
    outb(COM1 + 0, 0x03);    // Set divisor to 3 (lo byte) 38400 baud
    outb(COM1 + 1, 0x00);    //                  (hi byte)
    outb(COM1 + 3, 0x03);    // 8 bits, no parity, one stop bit
    outb(COM1 + 2, 0xC7);    // Enable FIFO, clear them, with 14-byte threshold
    outb(COM1 + 4, 0x0B);    // IRQs enabled, RTS/DSR set
}

int serial_can_write(void) {
    return inb(COM1 + 5) & 0x20;
}

void serial_putc(char c) {
    while (!serial_can_write());
    outb(COM1, c);
}

void serial_puts(const char* str) {
    for (const char* p = str; *p; p++) {
        if (*p == '\n') {
            serial_putc('\r');
        }
        serial_putc(*p);
    }
}

void serial_printf(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    
    for (const char* p = fmt; *p; p++) {
        if (*p == '%' && *(p + 1)) {
            p++;
            /* Support length prefix 'l' for 64-bit values (e.g. %lu, %ld, %lx) */
            if (*p == 'l' && *(p + 1)) {
                p++;
                switch (*p) {
                    case 'd': {
                        long val = va_arg(args, long);
                        if (val < 0) { serial_putc('-'); val = -val; }
                        char buf[32] = {0}; int idx = 0;
                        if (val == 0) buf[idx++] = '0';
                        while (val > 0) { buf[idx++] = '0' + (val % 10); val /= 10; }
                        for (int i = idx - 1; i >= 0; i--) serial_putc(buf[i]);
                        break;
                    }
                    case 'u': {
                        unsigned long val = va_arg(args, unsigned long);
                        char buf[32] = {0}; int idx = 0;
                        if (val == 0) buf[idx++] = '0';
                        while (val > 0) { buf[idx++] = '0' + (val % 10); val /= 10; }
                        for (int i = idx - 1; i >= 0; i--) serial_putc(buf[i]);
                        break;
                    }
                    case 'x': {
                        uint64_t value = va_arg(args, uint64_t);
                        const char hex[] = "0123456789abcdef";
                        char buf[20] = {0};
                        int idx = 0;
                        if (value == 0) {
                            serial_puts("0x0");
                        } else {
                            while (value > 0) {
                                buf[idx++] = hex[value & 0xF];
                                value >>= 4;
                            }
                            serial_puts("0x");
                            for (int i = idx - 1; i >= 0; i--) serial_putc(buf[i]);
                        }
                        break;
                    }
                    default:
                        /* fall-through to default handling below */
                        break;
                }
                continue;
            }

            switch (*p) {
                case 'd': {
                    int value = va_arg(args, int);
                    if (value < 0) {
                        serial_putc('-');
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
                        serial_putc(buf[i]);
                    }
                    break;
                }
                case 'u': {
                    unsigned int value = va_arg(args, unsigned int);
                    char buf[16] = {0}; int idx = 0;
                    if (value == 0) buf[idx++] = '0';
                    while (value > 0) { buf[idx++] = '0' + (value % 10); value /= 10; }
                    for (int i = idx - 1; i >= 0; i--) serial_putc(buf[i]);
                    break;
                }
                case 'x': {
                    uint64_t value = va_arg(args, uint64_t);
                    const char hex[] = "0123456789abcdef";
                    char buf[20] = {0};
                    int idx = 0;
                    if (value == 0) {
                        serial_puts("0x0");
                    } else {
                        while (value > 0) {
                            buf[idx++] = hex[value & 0xF];
                            value >>= 4;
                        }
                        serial_puts("0x");
                        for (int i = idx - 1; i >= 0; i--) {
                            serial_putc(buf[i]);
                        }
                    }
                    break;
                }
                case 's': {
                    const char* str = va_arg(args, const char*);
                    if (str) serial_puts(str);
                    break;
                }
                case 'c': {
                    int ch = va_arg(args, int);
                    serial_putc((char)ch);
                    break;
                }
                case '%': {
                    serial_putc('%');
                    break;
                }
                default:
                    serial_putc('%');
                    serial_putc(*p);
                    break;
            }
        } else {
            if (*p == '\n') {
                serial_putc('\r');
            }
            serial_putc(*p);
        }
    }
    
    va_end(args);
}
