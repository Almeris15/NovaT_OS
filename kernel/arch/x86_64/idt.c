#include <stdint.h>
#include <string.h>
#include <mm/vmm.h>
#include <mm/paging.h>
#include <drivers/serial.h>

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

/* Note: we no longer use a static `idt[]` in BSS. The IDT is built into
 * a runtime-allocated page (`idt_rt`) and `idt_ptr` references that page. */
static idt_ptr_t idt_ptr;

/* Bounded spin control (diagnostic): loop briefly after loading IDT so
 * COM1 breadcrumbs reach the serial log before a possible crash. The
 * loop is bounded to avoid hanging the VM indefinitely. */
volatile int idt_load_spin_timeout = 1000000;

/* Safe hex printer to avoid varargs during early boot (top-level helper) */
static void print_hex64(uint64_t v) {
    const char *hex = "0123456789ABCDEF";
    serial_puts("0x");
    for (int hi = 15; hi >= 0; --hi) {
        uint8_t nib = (v >> (hi * 4)) & 0xF;
        serial_putc(hex[nib]);
    }
}

/* Very-early COM1 helpers local to this file so we can emit deterministic
 * byte-by-byte breadcrumbs even if higher-level serial code is unavailable.
 */
static inline void com1_putc(char c) {
    __asm__ __volatile__("mov %0, %%al; mov $0x3F8, %%dx; out %%al, %%dx" :: "r"((unsigned char)c) : "al", "dx");
}

static void com1_puts(const char *s) {
    while (*s) com1_putc(*s++);
}

static void com1_hex64(uint64_t v) {
    const char *hex = "0123456789ABCDEF";
    com1_puts("0x");
    for (int hi = 15; hi >= 0; --hi) {
        uint8_t nib = (v >> (hi * 4)) & 0xF;
        com1_putc(hex[nib]);
    }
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
    /* Breadcrumb: entered idt_init */
    __asm__ __volatile__("mov $0x3F8, %%dx; mov $'0', %%al; out %%al, %%dx" ::: "dx", "al");
    /* Build the IDT into a page allocated at runtime in the higher-half
     * address space. Allocate a physical frame and map it to a chosen
     * high-half virtual address so we can write the descriptors into an
     * address that is guaranteed to be present in the page tables. */
    /* Instead of allocating a new higher-half page for the IDT, write
     * the IDT directly into the low identity-mapped area at physical
     * 0x90000 (accessed via the kernel high-half alias). This avoids
     * early page-table allocation/mapping complexity while we stabilize
     * boot ordering. */
    uint64_t idt_virt = KERNEL_BASE + 0x90000;
    idt_entry_t *idt_rt = (idt_entry_t *)idt_virt;
    memset(idt_rt, 0, IDT_ENTRIES * sizeof(idt_entry_t));
    /* Breadcrumb: after memset of low IDT alias */
    __asm__ __volatile__("mov $0x3F8, %%dx; mov $'2', %%al; out %%al, %%dx" ::: "dx", "al");

    /* Initialize IRQ handler table to a safe default */
    for (int i = 0; i < 16; i++) {
        irq_handlers[i] = default_irq_handler;
    }

    /* Set all 256 interrupt handlers
       - selector: code segment (0x08)
       - flags: P=1, DPL=0, Type=0xE (64-bit interrupt gate)
    */
    uint8_t flags = 0x8E; /* P=1, DPL=0, Type=0xE */
    for (int i = 0; i < IDT_ENTRIES; i++) {
        /* Emit sparse progress markers inside the loop to avoid spamming */
        if (i == 0) {
            __asm__ __volatile__("mov $0x3F8, %%dx; mov $'a', %%al; out %%al, %%dx" ::: "dx", "al");
        } else if (i == (IDT_ENTRIES/2)) {
            __asm__ __volatile__("mov $0x3F8, %%dx; mov $'b', %%al; out %%al, %%dx" ::: "dx", "al");
        } else if (i == (IDT_ENTRIES-1)) {
            __asm__ __volatile__("mov $0x3F8, %%dx; mov $'c', %%al; out %%al, %%dx" ::: "dx", "al");
        }
        /* The assembly `isr_stub_table` contains absolute addresses for
         * the ISR stubs as emitted by the assembler/linker. Adding
         * `KERNEL_BASE` here double-applies the higher-half alias and
         * produces incorrect handler addresses, which can cause invalid
         * IDT descriptors and faults. Use the linked addresses directly. */
        uint64_t real_offset = (uint64_t)isr_stub_table[i];
        idt_rt[i].offset_low  = real_offset & 0xFFFF;
        idt_rt[i].offset_mid  = (real_offset >> 16) & 0xFFFF;
        idt_rt[i].offset_high = (real_offset >> 32) & 0xFFFFFFFF;
        idt_rt[i].selector    = 0x08;
        /* Use IST1 for Double Fault (vector 8) so the CPU switches to
         * the dedicated IST stack defined in the TSS. This prevents
         * double-faults from attempting to use the possibly-corrupted
         * current stack and avoids a triple-fault reboot. */
        idt_rt[i].ist         = (i == 8) ? 1 : 0;
        idt_rt[i].flags       = flags;
        idt_rt[i].reserved    = 0;
    }

    /* Breadcrumb: finished filling runtime IDT entries */
    __asm__ __volatile__("mov $0x3F8, %%dx; mov $'3', %%al; out %%al, %%dx" ::: "dx", "al");

    /* Set IDT pointer to the runtime address we just populated */
    idt_ptr.offset = (uint64_t)idt_rt;
    idt_ptr.size   = IDT_ENTRIES * sizeof(idt_entry_t) - 1;

    /* Diagnostic: print first few isr_stub_table entries and raw IDT entries
     * to validate that descriptors point to the expected runtime addresses.
     * Use the kernel's simple %x printing to avoid complex varargs issues.
     */
    /* Diagnostic dump disabled to avoid triggering faults during early
     * stabilization. Emit a short COM1 breadcrumb instead so we know this
     * stage was reached. Re-enable the full diagnostic only when the
     * IDT/ISR addresses are confirmed correct. */
    __asm__ __volatile__("mov $0x3F8, %%dx; mov $'Z', %%al; out %%al, %%dx" ::: "dx", "al");

    /* We're already writing into the low IDT alias, so no extra copy needed. */
    __asm__ __volatile__("mov $0x3F8, %%dx; mov $'4', %%al; out %%al, %%dx" ::: "dx", "al");
}

/* Assembly functions (declared in idt.asm) */
extern void idt_load(idt_ptr_t* ptr);
/* New raw loader: idt_load_raw(offset, size) - builds packed descriptor in assembly */
extern void idt_load_raw(uint64_t offset, uint16_t size);
/* Read IDTR into memory: read_idtr(dest) writes 10-byte descriptor at dest */
extern void read_idtr(void* dest);

/* Public function to set up and load the IDT */
void idt_install(void) {
    idt_init();
    /* Build a local IDT descriptor on the stack and load it. Using a
     * stack-resident descriptor avoids relying on the global `idt_ptr`
     * memory location being mapped at the moment `lidt` executes. The
     * descriptor contains the runtime (higher-half) address already set
     * in idt_init(). */
    idt_ptr_t tmp;
    tmp.size = idt_ptr.size;
    tmp.offset = idt_ptr.offset;
    /* Minimal IDT load sequence (diagnostics suppressed). We still try
     * a low-IDT load first as a safety fallback then load the intended
     * runtime IDT. Emit compact COM1 breadcrumbs to observe progress. */
    __asm__ __volatile__("mov $0x3F8, %%dx; mov $'L', %%al; out %%al, %%dx" ::: "dx", "al");
    idt_load_raw(0x90000, tmp.size);
    __asm__ __volatile__("mov $0x3F8, %%dx; mov $'h', %%al; out %%al, %%dx" ::: "dx", "al");
    idt_load_raw(tmp.offset, tmp.size);
    __asm__ __volatile__("mov $0x3F8, %%dx; mov $'F', %%al; out %%al, %%dx" ::: "dx", "al");
    /* Bounded spin so breadcrumbs flush */
    volatile int t = idt_load_spin_timeout;
    while (t-- > 0) { __asm__ __volatile__("pause"); }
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
    /* Log exception number, name, and error code to serial immediately */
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
    serial_puts(" name=");
    if (num >= 0 && (size_t)num < (sizeof(exception_names) / sizeof(exception_names[0]))) {
        serial_puts(exception_names[num]);
    } else {
        serial_puts("Unknown");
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

    /* Page fault (exception 14): read CR2, print the faulting virtual
     * address and interpret the error-code bits, then let the VMM handle
     * recoverable demand-paging / CoW faults. */
    if (num == 14) {
        uint64_t cr2;
        __asm__ __volatile__("mov %%cr2, %0" : "=r"(cr2));
        serial_puts("CR2=0x");
        print_hex64(cr2);
        serial_puts("\r\n");
        serial_puts("PF err_code: P=");
        serial_putc((err_code & 1) ? '1' : '0');
        serial_puts(" (0=page not present, 1=protection violation)");
        serial_puts(" W/R=");
        serial_putc(((err_code >> 1) & 1) ? '1' : '0');
        serial_puts(" (0=read, 1=write)");
        serial_puts(" U/S=");
        serial_putc(((err_code >> 2) & 1) ? '1' : '0');
        serial_puts(" (0=supervisor, 1=user mode)");
        serial_puts(" RSV=");
        serial_putc(((err_code >> 3) & 1) ? '1' : '0');
        serial_puts(" (1=reserved bit violation in page table)");
        serial_puts(" I/D=");
        serial_putc(((err_code >> 4) & 1) ? '1' : '0');
        serial_puts(" (1=instruction fetch)");
        serial_puts("\r\n");
        /* Demand paging and CoW faults are expected recoverable exceptions. */
        vmm_page_fault_handler(err_code, cr2);
        return;
    }

    /* Double fault (exception 8): print a clear diagnostic before halting. */
    if (num == 8) {
        serial_puts("[EXCEPTION] Double Fault (exception 8): fatal processor exception - halting\r\n");
    }

    /* Print current RSP for debugging */
    uint64_t cur_rsp = 0;
    __asm__ __volatile__("mov %%rsp, %0" : "=r" (cur_rsp));
    /* Print RSP in hex (16 nibbles) */
    serial_puts("RSP=0x");
    for (int hi = 15; hi >= 0; --hi) {
        uint8_t nib = (cur_rsp >> (hi * 4)) & 0xF;
        char c = (nib < 10) ? ('0' + nib) : ('A' + (nib - 10));
        serial_putc(c);
    }
    serial_puts("\r\n");
    /* Print saved RIP (return instruction pointer) from the interrupt frame
     * The ISR stub pushes registers (15 regs = 120 bytes), then the stub
     * had pushed interrupt number and error code (16 bytes). The CPU-pushed
     * return RIP is located just above those, at offset +136 from cur RSP.
     */
    uint64_t saved_rip = 0;
    saved_rip = *((uint64_t*)(cur_rsp + 136));
    serial_puts("Saved RIP=0x");
    for (int hi = 15; hi >= 0; --hi) {
        uint8_t nib = (saved_rip >> (hi * 4)) & 0xF;
        char c = (nib < 10) ? ('0' + nib) : ('A' + (nib - 10));
        serial_putc(c);
    }
    serial_puts("\r\n");
    /* Print CR3 (current page-table base) for early debugging */
    uint64_t cr3 = 0;
    __asm__ __volatile__("mov %%cr3, %0" : "=r"(cr3));
    serial_puts("CR3=");
    print_hex64(cr3);
    serial_puts("\r\n");

    /* Emit a compact deterministic COM1 fallback block so QEMU serial
     * capture records register/state even if higher-level serial fails. */
    com1_puts("\n===EXC_START===\n");
    com1_puts("SavedRIP="); com1_hex64(saved_rip); com1_puts("\n");
    com1_puts("CR3="); com1_hex64(cr3); com1_puts("\n");
    com1_puts("RSP="); com1_hex64(cur_rsp); com1_puts("\n");
    com1_puts("===EXC_END===\n");
    /* Dump a few qwords at RSP for inspection */
    for (int q = 0; q < 6; ++q) {
        uint64_t val = *((uint64_t*)(cur_rsp + q * 8));
        serial_puts("M[");
        /* print index */
        serial_putc('0' + (q % 10));
        serial_puts("]=0x");
        for (int hi = 15; hi >= 0; --hi) {
            uint8_t nib = (val >> (hi * 4)) & 0xF;
            char c = (nib < 10) ? ('0' + nib) : ('A' + (nib - 10));
            serial_putc(c);
        }
        serial_puts("\r\n");
    }
    /* Also dump the words near the pushed interrupt frame (where the
     * interrupt number/error code and the CPU-pushed RIP/CS/RFLAGS live).
     * These are located at offsets +120..+200 from the current RSP after
     * the register pushes (8-byte words). Printing these helps locate the
     * saved RIP and CS for a faulting frame.
     */
    serial_puts("Frame words (offset from RSP):\r\n");
    for (int off = 120; off <= 200; off += 8) {
        uint64_t val = *((uint64_t*)(cur_rsp + off));
        /* print offset */
        serial_puts("  +");
        /* print decimal offset */
        uint32_t dec = off;
        char bufd[16]; int di = 0; uint32_t nd = dec;
        do { bufd[di++] = '0' + (nd % 10); nd /= 10; } while (nd > 0);
        while (di > 0) serial_putc(bufd[--di]);
        serial_puts(": 0x");
        for (int hi = 15; hi >= 0; --hi) {
            uint8_t nib = (val >> (hi * 4)) & 0xF;
            char c = (nib < 10) ? ('0' + nib) : ('A' + (nib - 10));
            serial_putc(c);
        }
        serial_puts("\r\n");
    }
    
    /* Don't try to print to VGA during exception - causes more exceptions! */
    /* Just halt */
    for (;;) {
        __asm__ __volatile__("cli; hlt");
    }
}

/* IRQ breadcrumb called from assembly IRQ stub; prints IRQ number and saved RIP */
void irq_breadcrumb(int irq, const uint64_t* frame) {
    /* Print IRQ number */
    serial_puts("[IRQ] num=");
    serial_printf("%d", irq);
    serial_puts(" ");

    uint64_t saved_rip = frame[17];

    serial_puts("saved_rip=");
    serial_printf("%x\n", saved_rip);
}

/* Install an IRQ handler */
void idt_install_irq(int irq, uint64_t (*handler)(void*)) {
    if (irq < 16) {
        irq_handlers[irq] = handler;
    }
}
