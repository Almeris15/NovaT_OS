#include <stdint.h>
#include <string.h>
#include "vmm.h"
#include "serial.h"

/* IDT Gate Descriptor (64-bit is 16 bytes) */
typedef struct {
    uint16_t offset_low;   /* Low 16 bits of handler address */
    uint16_t selector;     /* Code segment selector */
    uint8_t ist;           /* Interrupt Stack Table offset (0 = not used) */
    uint8_t flags;         /* P, DPL, Type */
    uint16_t offset_mid;   /* Mid 16 bits of handler address */
    uint32_t offset_high;  /* High 32 bits of handler address */
    uint32_t reserved;     /* Must be 0 */
} __attribute__((packed)) idt_entry_t;

/* IDT Descriptor (for LIDT instruction) */
typedef struct {
    uint16_t size;
    uint64_t offset;
} __attribute__((packed)) idt_ptr_t;

#define IDT_ENTRIES 256

static idt_entry_t idt[IDT_ENTRIES];
static idt_ptr_t idt_ptr;

/* Helper: Create an IDT gate descriptor */
static void idt_set_entry(int index, uint64_t offset, uint16_t selector, uint8_t flags) {
    idt[index].offset_low  = offset & 0xFFFF;
    idt[index].offset_mid  = (offset >> 16) & 0xFFFF;
    idt[index].offset_high = (offset >> 32) & 0xFFFFFFFF;
    idt[index].selector    = selector;
    idt[index].ist         = 0;
    idt[index].flags       = flags;
    idt[index].reserved    = 0;
}

/* Default interrupt handler (stub) */
extern uint64_t isr_stub_table[256];

/* IRQ handlers array - declared in idt.asm */
extern uint64_t (*irq_handlers[16])(void*);

/* Default IRQ handler (does nothing) */
static uint64_t default_irq_handler(void* frame) {
    (void)frame;
    /* Send EOI to PIC */
    __asm__ __volatile__(
        "mov $0x20, %%al; mov $0x20, %%dx; out %%al, %%dx"
        : : : "al", "dx"
    );
    return 0;
}

/* Initialize IDT with interrupt stub handlers */
void idt_init(void) {
    memset(idt, 0, sizeof(idt));

    /* Initialize IRQ handler table to a safe default */
    for (int i = 0; i < 16; i++) {
        irq_handlers[i] = default_irq_handler;
    }

    /* Set all 256 interrupt handlers
       - selector: code segment (0 in long mode)
       - flags: P=1, DPL=0, Type=0xE (64-bit interrupt gate)
    */
    uint8_t flags = 0x8E; /* P=1, DPL=0, Type=0xE */
    
    for (int i = 0; i < IDT_ENTRIES; i++) {
        idt_set_entry(i, isr_stub_table[i], 0x08, flags);
        /* Set IST1 for double fault (vector 8) to use separate stack */
        if (i == 8) {
            idt[i].ist = 1;
        }
    }

    /* Set IDT pointer */
    idt_ptr.offset = (uint64_t)&idt;
    idt_ptr.size   = sizeof(idt) - 1;
}

/* Assembly function (declared in idt.asm) */
extern void idt_load(idt_ptr_t* ptr);

/* Public function to set up and load the IDT */
void idt_install(void) {
    idt_init();
    idt_load(&idt_ptr);
}

/* Exception names for debugging */
static const char* exception_names[] __attribute__((unused)) = {
    "Division by Zero",
    "Debug",
    "Non-maskable Interrupt",
    "Breakpoint",
    "Overflow",
    "Bound Range Exceeded",
    "Invalid Opcode",
    "Device Not Available",
    "Double Fault",
    "Coprocessor Segment Overrun",
    "Invalid TSS",
    "Segment Not Present",
    "Stack Segment Fault",
    "General Protection Fault",
    "Page Fault",
    "Reserved",
    "x87 Floating Point",
    "Alignment Check",
    "Machine Check",
    "SIMD Exception"
};

/* Exception handler stub (called by asm stubs) */
void exception_handler(int num, uint64_t err_code) {
    /* Log to serial immediately */
    serial_puts("\r\n[EXCEPTION] num=");
    char buf[16];
    int i = 0;
    uint32_t n = num;
    do {
        buf[i++] = '0' + (n % 10);
        n /= 10;
    } while (n > 0);
    while (i > 0) {
        serial_putc(buf[--i]);
    }
    serial_puts(" err=");
    i = 0;
    uint64_t e = err_code;
    do {
        buf[i++] = '0' + (e % 10);
        e /= 10;
    } while (e > 0);
    while (i > 0) {
        serial_putc(buf[--i]);
    }
    serial_puts("\r\n");
    
    /* Page fault (exception 14) */
    if (num == 14) {
        uint64_t cr2;
        __asm__ __volatile__("mov %%cr2, %0" : "=r"(cr2));
        vmm_page_fault_handler(err_code, cr2);
        return;
    }
    
    /* Don't try to print to VGA during exception - causes more exceptions! */
    /* Just halt */
    for (;;) {
        __asm__ __volatile__("cli; hlt");
    }
}

/* Install an IRQ handler */
void idt_install_irq(int irq, uint64_t (*handler)(void*)) {
    if (irq < 16) {
        irq_handlers[irq] = handler;
    }
}
