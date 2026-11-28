#include <drivers/serial.h>
#include <stdarg.h>
#include <stdint.h>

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

/* Emit an unsigned value in the given base. When `prefix` is set a "0x" is
 * written first (the historical behaviour of the bare %x/%lx formats that the
 * kernel logs rely on). Explicit-width formats such as %02x/%08x suppress the
 * prefix so callers can build padded fields like "00:1f.3". */
static void serial_print_unsigned(uint64_t value, unsigned base, int width,
                                  char pad, int prefix) {
    const char digits[] = "0123456789abcdef";
    char buf[32];
    int len = 0;

    if (value == 0) {
        buf[len++] = '0';
    } else {
        while (value > 0) {
            buf[len++] = digits[value % base];
            value /= base;
        }
    }

    if (prefix) {
        serial_puts("0x");
    }
    for (int i = len; i < width; i++) {
        serial_putc(pad);
    }
    for (int i = len - 1; i >= 0; i--) {
        serial_putc(buf[i]);
    }
}

static void serial_print_signed(int64_t value, int width, char pad) {
    uint64_t magnitude;
    int negative = value < 0;

    if (negative) {
        /* Negate in unsigned space so INT64_MIN does not overflow. */
        magnitude = (uint64_t)(-(value + 1)) + 1;
    } else {
        magnitude = (uint64_t)value;
    }

    /* Reserve one column for the sign when a width is requested. */
    if (negative && width > 0) {
        width--;
    }
    if (negative) {
        serial_putc('-');
    }
    serial_print_unsigned(magnitude, 10, width, pad, 0);
}

void serial_printf(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);

    for (const char* p = fmt; *p; p++) {
        if (*p == '%' && *(p + 1)) {
            p++;

            /* Parse zero padding and field width ("%02x", "%08x"). */
            int zero_pad = 0;
            int width = 0;
            int have_width = 0;
            if (*p == '0' && p[1] >= '0' && p[1] <= '9') {
                zero_pad = 1;
                p++;
                have_width = 1;
            }
            while (*p >= '0' && *p <= '9') {
                width = width * 10 + (*p - '0');
                p++;
                have_width = 1;
            }

            /* Optional length modifiers. */
            int long_arg = 0;
            int long_long_arg = 0;
            if (*p == 'l') {
                p++;
                long_arg = 1;
                if (*p == 'l') {
                    p++;
                    long_arg = 0;
                    long_long_arg = 1;
                }
            } else if (*p == 'z') {
                p++;
                long_arg = 1;
            }

            char pad = zero_pad ? '0' : ' ';
            uint64_t value;

            switch (*p) {
                case 'd':
                case 'i': {
                    int64_t signed_value;
                    if (long_long_arg) {
                        signed_value = va_arg(args, long long);
                    } else if (long_arg) {
                        signed_value = va_arg(args, long);
                    } else {
                        signed_value = va_arg(args, int);
                    }
                    serial_print_signed(signed_value, width, pad);
                    break;
                }
                case 'u':
                    if (long_long_arg) {
                        value = va_arg(args, unsigned long long);
                    } else if (long_arg) {
                        value = va_arg(args, unsigned long);
                    } else {
                        value = va_arg(args, unsigned int);
                    }
                    serial_print_unsigned(value, 10, width, pad, 0);
                    break;
                case 'x':
                case 'X':
                    if (long_long_arg) {
                        value = va_arg(args, unsigned long long);
                    } else if (long_arg) {
                        value = va_arg(args, unsigned long);
                    } else {
                        value = va_arg(args, unsigned int);
                    }
                    /* Preserve the "0x" prefix only for bare %x/%lx; explicit
                     * widths are formatted as plain padded fields. */
                    serial_print_unsigned(value, 16, width, pad, !have_width);
                    break;
                case 'p':
                    value = (uintptr_t)va_arg(args, void*);
                    serial_print_unsigned(value, 16, width, pad, 1);
                    break;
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
