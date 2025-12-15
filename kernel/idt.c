#include <stdint.h>
#include <string.h>
#include "vmm.h"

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
static const char* exception_names[] = {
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
    /* Page fault (exception 14) */
    if (num == 14) {
        uint64_t cr2;
        __asm__ __volatile__("mov %%cr2, %0" : "=r"(cr2));
        vmm_page_fault_handler(err_code, cr2);
        return;
    }
    
    if (num < 20) {
        volatile uint16_t* vga = (uint16_t*)0xB8000;
        const char* name = exception_names[num];
        
        /* Print exception info */
        const char* prefix = "EXCEPTION: ";
        int col = 0;
        for (const char* p = prefix; *p; p++, col++) {
            vga[col] = (*p) | ((0x4C) << 8); /* Light Red on Red */
        }
        for (const char* p = name; *p; p++, col++) {
            vga[col] = (*p) | ((0x4C) << 8);
        }
    }
    
    /* Halt */
    for (;;) {
        __asm__ __volatile__("hlt");
    }
}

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

/* Install an IRQ handler */
void idt_install_irq(int irq, uint64_t (*handler)(void*)) {
    if (irq < 16) {
        irq_handlers[irq] = handler;
    }
}
