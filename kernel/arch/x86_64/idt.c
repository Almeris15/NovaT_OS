#include <stdint.h>
#include <stddef.h>
#include <lib/string.h>
#include <mm/vmm.h>
#include <mm/paging.h>
#include <drivers/serial.h>
#include <drivers/console.h>
#include <drivers/timer.h>
#include <task/task.h>
#include <arch/x86_64/apic.h>
#include <arch/x86_64/idt.h>

/* IDT gate descriptor (16 bytes in 64-bit mode). */
typedef struct {
    uint16_t offset_low;   /* Low 16 bits of handler address */
    uint16_t selector;     /* Code segment selector */
    uint8_t ist;           /* Interrupt Stack Table index (0 = none) */
    uint8_t flags;         /* P, DPL, gate type */
    uint16_t offset_mid;   /* Mid 16 bits of handler address */
    uint32_t offset_high;  /* High 32 bits of handler address */
    uint32_t reserved;     /* Must be 0 */
} __attribute__((packed)) idt_entry_t;

typedef struct {
    uint16_t size;
    uint64_t offset;
} __attribute__((packed)) idt_ptr_t;

#define IDT_ENTRIES 256

/* Gate flags: present, DPL, 64-bit interrupt gate (type 0xE). */
#define IDT_GATE_DPL0 0x8E
#define IDT_GATE_DPL3 0xEE

/* Vectors that user code may raise directly (DPL=3). */
#define IDT_USER_VECTOR_BREAKPOINT 3
#define IDT_USER_VECTOR_OVERFLOW   4
#define IDT_USER_VECTOR_BOUND      5

/* IST slots configured by tss_init(). */
#define IDT_IST_DOUBLE_FAULT 1
#define IDT_IST_NMI          2

#define PIC_MASTER_CMD 0x20
#define PIC_SLAVE_CMD  0xA0
#define PIC_EOI        0x20

#define PIC_IRQ_COUNT 16

static idt_ptr_t idt_ptr;

/* IRQ handler table, defined in idt.asm. */
extern uint64_t (*irq_handlers[16])(void*);
extern uint64_t isr_stub_table[256];

/* Assembly entry point (defined in idt.asm). */
extern void idt_load(idt_ptr_t* ptr);

/* Per-IRQ accounting. Used by the audit diagnostics and the shell. */
static volatile uint64_t irq_counts[PIC_IRQ_COUNT];
static volatile uint64_t irq_spurious_counts[PIC_IRQ_COUNT];
static volatile uint64_t lapic_spurious_count;

static inline void outb(uint16_t port, uint8_t value) {
    __asm__ __volatile__("outb %0, %1" : : "a"(value), "Nd"(port));
}

static inline uint8_t inb(uint16_t port) {
    uint8_t value;
    __asm__ __volatile__("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

/* Ask the 8259 for the in-service register (OCW3 = read ISR). */
static uint8_t pic_read_isr(uint16_t command_port) {
    outb(command_port, 0x0B);
    return inb(command_port);
}

/* A spurious IRQ7/IRQ15 is recognised by the absence of the corresponding
 * in-service bit. IRQ15 additionally requires an EOI to the master because
 * the slave was reached through the cascade. */
static int irq_is_spurious(int irq) {
    if (irq == 7) {
        return (pic_read_isr(PIC_MASTER_CMD) & 0x80) == 0;
    }
    if (irq == 15) {
        return (pic_read_isr(PIC_SLAVE_CMD) & 0x80) == 0;
    }
    return 0;
}

static void pic_send_eoi(int irq) {
    if (irq >= 8) {
        outb(PIC_SLAVE_CMD, PIC_EOI);
    }
    outb(PIC_MASTER_CMD, PIC_EOI);
}

/* Default handler: nothing to do beyond the EOI sent by irq_dispatch. */
static uint64_t default_irq_handler(void* frame) {
    (void)frame;
    return 0;
}

void idt_init(void) {
    /* The IDT lives at the high-half alias of physical 0x90000. The boot
     * page tables map the low 4 GiB both identity and through PML4[256],
     * so this address is valid before the VMM allocates anything. */
    uint64_t idt_virt = KERNEL_BASE + 0x90000;
    idt_entry_t* idt_rt = (idt_entry_t*)idt_virt;
    memset(idt_rt, 0, IDT_ENTRIES * sizeof(idt_entry_t));

    for (int i = 0; i < PIC_IRQ_COUNT; i++) {
        irq_handlers[i] = default_irq_handler;
    }

    for (int i = 0; i < IDT_ENTRIES; i++) {
        uint64_t handler = isr_stub_table[i];

        uint8_t flags = IDT_GATE_DPL0;
        if (i == IDT_USER_VECTOR_BREAKPOINT ||
            i == IDT_USER_VECTOR_OVERFLOW ||
            i == IDT_USER_VECTOR_BOUND) {
            flags = IDT_GATE_DPL3;
        }

        idt_rt[i].offset_low  = handler & 0xFFFF;
        idt_rt[i].offset_mid  = (handler >> 16) & 0xFFFF;
        idt_rt[i].offset_high = (handler >> 32) & 0xFFFFFFFF;
        idt_rt[i].selector    = 0x08;
        idt_rt[i].ist = (i == 8) ? IDT_IST_DOUBLE_FAULT :
                        (i == 2) ? IDT_IST_NMI : 0;
        idt_rt[i].flags       = flags;
        idt_rt[i].reserved    = 0;
    }

    idt_ptr.offset = (uint64_t)idt_rt;
    idt_ptr.size   = IDT_ENTRIES * sizeof(idt_entry_t) - 1;
}

void idt_install(void) {
    idt_init();
    idt_load(&idt_ptr);
}

/* ---------------------------------------------------------------- */
/* Exception diagnostics                                             */
/* ---------------------------------------------------------------- */

static const char* exception_name(uint64_t vector) {
    switch (vector) {
        case 0:  return "Divide Error";
        case 1:  return "Debug";
        case 2:  return "NMI";
        case 3:  return "Breakpoint";
        case 4:  return "Overflow";
        case 5:  return "Bound Range";
        case 6:  return "Invalid Opcode";
        case 7:  return "Device Not Available";
        case 8:  return "Double Fault";
        case 9:  return "Coprocessor Segment Overrun";
        case 10: return "Invalid TSS";
        case 11: return "Segment Not Present";
        case 12: return "Stack Segment";
        case 13: return "General Protection";
        case 14: return "Page Fault";
        case 16: return "x87 Floating Point";
        case 17: return "Alignment Check";
        case 18: return "Machine Check";
        case 19: return "SIMD Floating Point";
        case 20: return "Virtualization";
        case 21: return "Control Protection";
        case 29: return "VMM Communication";
        case 30: return "Security";
        default: return "Unknown";
    }
}

/* Trap-class exceptions leave RIP after the faulting instruction, so they
 * can be logged and resumed. #PF is resumed only by the VMM when it can
 * satisfy demand paging or CoW. */
static int exception_is_resumable(uint64_t vector) {
    return vector == 1 || vector == 3 || vector == 4 || vector == 5;
}

static uint64_t frame_kernel_rsp(const irq_frame_t* frame) {
    return frame->rsp;
}

void exception_dispatch(void* frame_ptr) {
    irq_frame_t* frame = (irq_frame_t*)frame_ptr;
    uint64_t vector = frame->int_no;
    uint64_t err = frame->err_code;
    int from_user = (frame->cs & 3) == 3;
    uint64_t rsp = from_user ? frame->rsp : frame_kernel_rsp(frame);
    uint64_t cr2 = 0;

    if (vector == 14) {
        __asm__ __volatile__("mov %%cr2, %0" : "=r"(cr2));
    }

    serial_printf("[exc] vector=%d name=%s err=%d rip=%lx cs=%lx rflags=%lx rsp=%lx\n",
                  (int)vector, exception_name(vector), (int)err,
                  frame->rip, frame->cs, frame->rflags, rsp);
    if (from_user) {
        serial_printf("[exc] from=user\n");
    }

    if (vector == 14) {
        serial_printf("[exc] cr2=%lx present=%d write=%d user=%d reserved=%d fetch=%d\n",
                      cr2, (int)(err & 1), (int)((err >> 1) & 1),
                      (int)((err >> 2) & 1), (int)((err >> 3) & 1),
                      (int)((err >> 4) & 1));
        /* Demand paging and CoW faults are recoverable; the VMM either
         * fixes the mapping or terminates the user task. */
        vmm_page_fault_handler(err, cr2);
        return;
    }

    if (vector == 13) {
        /* A fault on iretq leaves the attempted return frame directly above
         * the exception frame. */
        irq_frame_t* target = (irq_frame_t*)((uintptr_t)frame + sizeof(irq_frame_t));
        serial_printf("[exc] iret target: int=%d rip=%lx cs=%lx rflags=%lx rsp=%lx ss=%lx\n",
                      (int)target->int_no, target->rip, target->cs,
                      target->rflags, target->rsp, target->ss);
    }

    if (exception_is_resumable(vector)) {
        serial_printf("[exc] resumable=1 vector=%d\n", (int)vector);
        return;
    }

    serial_printf("[exc] fatal=1 vector=%d\n", (int)vector);
    if (vector == 8) {
        serial_puts("[exc] double fault: halting\n");
    }
    for (;;) {
        __asm__ __volatile__("cli; hlt");
    }
}

/* ---------------------------------------------------------------- */
/* Hardware interrupt dispatch                                       */
/* ---------------------------------------------------------------- */

uint64_t irq_dispatch(void* frame_ptr) {
    irq_frame_t* frame = (irq_frame_t*)frame_ptr;
    uint64_t vector = frame->int_no;
    uint64_t new_rsp = 0;

    if (vector == APIC_TIMER_VECTOR) {
        new_rsp = timer_handler(frame);
        lapic_eoi();
        return new_rsp;
    }

    if (vector == APIC_SPURIOUS_VECTOR) {
        lapic_spurious_count++;
        serial_printf("[irq] spurious lapic count=%d\n",
                      (int)lapic_spurious_count);
        return 0;
    }

    if (vector >= 32 && vector < 48) {
        int irq = (int)(vector - 32);

        if (irq == 0 && (pic_read_isr(PIC_MASTER_CMD) & 0x01) == 0) {
            /* sys_yield() raises int $0x20 directly. No IRQ0 is in service
             * in that case, so reschedule without advancing the clock or
             * counting a hardware interrupt. On the LAPIC-timer profile IRQ0
             * stays masked and every vector 32 arrives here. */
            return timer_yield(frame);
        }

        irq_counts[irq]++;

        if (irq_is_spurious(irq)) {
            irq_spurious_counts[irq]++;
            uint64_t count = irq_spurious_counts[irq];
            /* Log the first occurrence and then sparsely so a storm cannot
             * flood the serial log. */
            if (count == 1 || (count % 1000) == 0) {
                serial_printf("[irq] spurious irq=%d count=%d\n",
                              irq, (int)count);
            }
            if (irq == 15) {
                /* The slave was reached through the master cascade. */
                outb(PIC_MASTER_CMD, PIC_EOI);
            }
            return 0;
        }

        uint64_t (*handler)(void*) = irq_handlers[irq];
        if (handler) {
            new_rsp = handler(frame);
        }
        pic_send_eoi(irq);
        return new_rsp;
    }

    serial_printf("[irq] unexpected vector=%d\n", (int)vector);
    return 0;
}

void idt_install_irq(int irq, uint64_t (*handler)(void*)) {
    if (irq >= 0 && irq < PIC_IRQ_COUNT) {
        irq_handlers[irq] = handler ? handler : default_irq_handler;
    }
}

uint64_t irq_get_count(int irq) {
    if (irq < 0 || irq >= PIC_IRQ_COUNT) return 0;
    return irq_counts[irq];
}

uint64_t irq_get_spurious_count(int irq) {
    if (irq < 0 || irq >= PIC_IRQ_COUNT) return 0;
    return irq_spurious_counts[irq];
}

uint64_t irq_get_lapic_spurious_count(void) {
    return lapic_spurious_count;
}

void irq_print_stats(void) {
    console_write("[irq] pic counts:");
    for (int i = 0; i < PIC_IRQ_COUNT; i++) {
        if (irq_counts[i] || irq_spurious_counts[i]) {
            console_printf(" %d=%d/%d", i, (int)irq_counts[i],
                           (int)irq_spurious_counts[i]);
        }
    }
    console_write("\n");
    console_printf("[irq] lapic spurious=%d\n", (int)lapic_spurious_count);
}

#if defined(INTERRUPT_TEST) && INTERRUPT_TEST
void irq_self_test(void) {
    /* Breakpoint: trap-class exception that must be logged and resumed. */
    serial_puts("[irq-test] triggering breakpoint\n");
    __asm__ __volatile__("int3");
    serial_puts("[irq-test] breakpoint recovered\n");

    /* Exercise the real spurious-IRQ path with a synthetic frame while the
     * PIC has no in-service bit for IRQ7/IRQ15. This must log and return. */
    irq_frame_t probe;
    memset(&probe, 0, sizeof(probe));

    probe.int_no = 32 + 7;
    irq_dispatch(&probe);
    probe.int_no = 32 + 15;
    irq_dispatch(&probe);

    if (irq_get_spurious_count(7) != 1 || irq_get_spurious_count(15) != 1) {
        serial_puts("[irq-test] FAIL spurious counters\n");
        return;
    }
    serial_puts("[irq-test] spurious IRQ7 and IRQ15 handled\n");
    serial_puts("[irq-test] PASS\n");
}
#endif
