#include <panic.h>
#include <drivers/console.h>
#include <drivers/serial.h>
#include <stdint.h>
#include <string.h>
#include <debug/kdump.h>

/* Enhanced kernel panic: prints message, file:line and CPU registers to
 * both console and serial. Useful for post-mortem debugging. */
void kernel_panic(const char* msg, const char* file, int line) {
    /* Capture registers */
    uint64_t rip = (uint64_t)__builtin_return_address(0);
    uint64_t rsp, rbp, rax, rbx, rcx, rdx, rsi, rdi;
    uint64_t r8, r9, r10, r11, r12, r13, r14, r15, cr2;

    __asm__ __volatile__("mov %%rsp, %0" : "=r" (rsp));
    __asm__ __volatile__("mov %%rbp, %0" : "=r" (rbp));
    __asm__ __volatile__("mov %%rax, %0" : "=r" (rax));
    __asm__ __volatile__("mov %%rbx, %0" : "=r" (rbx));
    __asm__ __volatile__("mov %%rcx, %0" : "=r" (rcx));
    __asm__ __volatile__("mov %%rdx, %0" : "=r" (rdx));
    __asm__ __volatile__("mov %%rsi, %0" : "=r" (rsi));
    __asm__ __volatile__("mov %%rdi, %0" : "=r" (rdi));
    __asm__ __volatile__("mov %%r8, %0"  : "=r" (r8));
    __asm__ __volatile__("mov %%r9, %0"  : "=r" (r9));
    __asm__ __volatile__("mov %%r10, %0" : "=r" (r10));
    __asm__ __volatile__("mov %%r11, %0" : "=r" (r11));
    __asm__ __volatile__("mov %%r12, %0" : "=r" (r12));
    __asm__ __volatile__("mov %%r13, %0" : "=r" (r13));
    __asm__ __volatile__("mov %%r14, %0" : "=r" (r14));
    __asm__ __volatile__("mov %%r15, %0" : "=r" (r15));
    __asm__ __volatile__("mov %%cr2, %0" : "=r" (cr2));

    /* Disable interrupts */
    __asm__ __volatile__("cli");

    /* Capture crash dump via kdump if initialized */
    if (kdump_get_status() != NULL && kdump_get_status()[0] != '\0') {
        crash_info_t* info = kdump_get_crash_info();
        if (info) {
            strncpy(info->reason, msg ? msg : "panic", sizeof(info->reason) - 1);
            info->rip = rip;
            info->rsp = rsp;
            info->fault_addr = cr2;
        }
        kdump_capture(KDUMP_ALL);
        kdump_write_serial();
    }

    /* Print header */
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

    /* Print registers */
    console_set_color(VGA_LIGHTGRAY, VGA_BLACK);
    console_printf("RIP: %x\n", (uint64_t)rip);
    console_printf("RSP: %x RBP: %x\n", (uint64_t)rsp, (uint64_t)rbp);
    console_printf("RAX: %x RBX: %x RCX: %x RDX: %x\n", rax, rbx, rcx, rdx);
    console_printf("RSI: %x RDI: %x\n", rsi, rdi);
    console_printf("R8:  %x R9:  %x R10: %x R11: %x\n", r8, r9, r10, r11);
    console_printf("R12: %x R13: %x R14: %x R15: %x\n", r12, r13, r14, r15);
    console_printf("CR2: %x\n", cr2);

    /* Mirror to serial */
    serial_puts("\n\n*** KERNEL PANIC ***\n");
    serial_puts(msg);
    serial_puts("\nLocation: ");
    serial_puts(file);
    serial_printf(":%d\n", line);
    serial_printf("RIP: %lx\n", (unsigned long)rip);
    serial_printf("RSP: %lx RBP: %lx\n", (unsigned long)rsp, (unsigned long)rbp);
    serial_printf("RAX: %lx RBX: %lx RCX: %lx RDX: %lx\n", (unsigned long)rax, (unsigned long)rbx, (unsigned long)rcx, (unsigned long)rdx);
    serial_printf("RSI: %lx RDI: %lx\n", (unsigned long)rsi, (unsigned long)rdi);
    serial_printf("R8:  %lx R9:  %lx R10: %lx R11: %lx\n", (unsigned long)r8, (unsigned long)r9, (unsigned long)r10, (unsigned long)r11);
    serial_printf("R12: %lx R13: %lx R14: %lx R15: %lx\n", (unsigned long)r12, (unsigned long)r13, (unsigned long)r14, (unsigned long)r15);
    serial_printf("CR2: %lx\n", (unsigned long)cr2);

    /* Halt forever */
    for (;;) {
        __asm__ __volatile__("hlt");
    }
}
