#ifndef _IDT_H
#define _IDT_H

#include <stdint.h>

/* Initialize and load the IDT. */
void idt_install(void);

/* Install an IRQ handler (0-15). The handler receives the saved
 * irq_frame_t and may return a new stack pointer for a context switch. */
void idt_install_irq(int irq, uint64_t (*handler)(void* frame));

/* C entry points used by the assembly stubs. */
void exception_dispatch(void* frame);
uint64_t irq_dispatch(void* frame);

/* Per-IRQ accounting (the second value counts spurious IRQ7/IRQ15). */
uint64_t irq_get_count(int irq);
uint64_t irq_get_spurious_count(int irq);
uint64_t irq_get_lapic_spurious_count(void);
void irq_print_stats(void);

#if defined(INTERRUPT_TEST) && INTERRUPT_TEST
/* Boot-time self-test used by `make interrupt-test`. */
void irq_self_test(void);
#endif

#endif
