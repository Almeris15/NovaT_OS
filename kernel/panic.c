#include "panic.h"
#include "console.h"
#include "serial.h"

void kernel_panic(const char* msg, const char* file, int line) {
    /* Disable interrupts */
    __asm__ __volatile__("cli");
    
    /* Print to console */
    console_set_color(VGA_WHITE, VGA_RED);
    console_write("\n\n*** KERNEL PANIC ***\n");
    console_set_color(VGA_LIGHTRED, VGA_BLACK);
    console_write(msg);
    console_write("\n");
    console_set_color(VGA_YELLOW, VGA_BLACK);
    console_write("Location: ");
    console_write(file);
    console_write(":");
    console_printf("%d\n", line);
    
    /* Print to serial */
    serial_puts("\n\n*** KERNEL PANIC ***\n");
    serial_puts(msg);
    serial_puts("\nLocation: ");
    serial_puts(file);
    serial_printf(":%d\n", line);
    
    /* Halt forever */
    for (;;) {
        __asm__ __volatile__("hlt");
    }
}
