#ifndef _IDT_H
#define _IDT_H

#include <stdint.h>

/* Initialize and load the IDT */
void idt_install(void);

/* Install an IRQ handler (frame pointer passed in rdi) */
void idt_install_irq(int irq, uint64_t (*handler)(void* frame));

#endif
