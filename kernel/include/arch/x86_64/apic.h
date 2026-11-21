#ifndef _APIC_H
#define _APIC_H

#include <stdint.h>

/* IA32_APIC_BASE MSR */
#define MSR_IA32_APIC_BASE 0x1B

/* MSR read/write helpers */
static inline uint64_t rdmsr(uint32_t msr) {
    uint32_t lo, hi;
    __asm__ __volatile__("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
    return ((uint64_t)hi << 32) | (uint64_t)lo;
}

static inline void wrmsr(uint32_t msr, uint64_t val) {
    __asm__ __volatile__("wrmsr" : : "c"(msr), "a"((uint32_t)val), "d"((uint32_t)(val >> 32)));
}

/* APIC base address (default) */
#define APIC_BASE_DEFAULT   0xFEE00000

/* Interrupt vectors owned by the local APIC. Both must have IDT entries. */
#define APIC_TIMER_VECTOR    0xF0
#define APIC_SPURIOUS_VECTOR 0xFF

/* APIC register offsets (xAPIC MMIO) */
#define APIC_ID       0x0020  /* Local APIC ID register */
#define APIC_VERSION  0x0030  /* Local APIC Version register */
#define APIC_TPR      0x0080  /* Task Priority Register */
#define APIC_EOI      0x00B0  /* End of Interrupt Register */
#define APIC_LVT_TIMER 0x0320 /* LVT Timer Register */
#define APIC_INIT_CR  0x0300  /* Interrupt Command Register */

/* Extended APIC register offsets */
#define APIC_SVR      0x00F0
#define APIC_LVT_LINT0 0x0350
#define APIC_LVT_LINT1 0x0360
#define APIC_TIMER_INIT 0x0380
#define APIC_TIMER_CURRENT 0x0390
#define APIC_TIMER_DIV  0x03E0

/* SVR bits */
#define APIC_SVR_ENABLE     (1 << 8)

/* LVT mask */
#define APIC_LVT_MASK        (1 << 16)

/* LVT delivery-mode field (bits 8-10). */
#define APIC_LVT_DELIVERY_SHIFT 8
#define APIC_DELIVERY_FIXED     0
#define APIC_DELIVERY_NMI       4
#define APIC_DELIVERY_EXTINT    7

/* Timer divide values */
#define APIC_DIV_1       0xB
#define APIC_DIV_2       0x0
#define APIC_DIV_4       0x1
#define APIC_DIV_8       0x2
#define APIC_DIV_16      0x3
#define APIC_DIV_32      0x4
#define APIC_DIV_64      0x5
#define APIC_DIV_128     0x6

/* Timer modes */
#define APIC_TIMER_ONESHOT   0
#define APIC_TIMER_PERIODIC  1

/* Read an APIC register (MMIO) */
static inline uint32_t apic_read(uint32_t reg) {
    return *(volatile uint32_t*)((uintptr_t)APIC_BASE_DEFAULT + reg);
}

/* Write an APIC register (MMIO) */
static inline void apic_write(uint32_t reg, uint32_t val) {
    *(volatile uint32_t*)((uintptr_t)APIC_BASE_DEFAULT + reg) = val;
}

/* Send EOI to local APIC */
static inline void apic_eoi(void) {
    apic_write(APIC_EOI, 0);
}

/* IOAPIC registers */
#define IOAPIC_REGSEL    0x00
#define IOAPIC_WINDOW    0x10
#define IOAPIC_EOI       0x40

/* I/O APIC base address (typically 0xFEC00000). */
extern volatile uint32_t *ioapic_base;

/* IOAPIC register indices */
#define IOAPIC_ID        0x00
#define IOAPIC_VERSION   0x01
#define IOAPIC_ARB       0x02
#define IOAPIC_REDTBL0   0x10
#define IOAPIC_REDTBL(n) (0x10 + 2*(n))

/* Redirection table entry bits */
#define IOAPIC_INT_MASK       (1 << 16)
#define IOAPIC_TRIGGER_LEVEL  (1 << 15)
#define IOAPIC_REMOTE_IRR     (1 << 14)
#define IOAPIC_DELIVERY_PEND  (1 << 12)
#define IOAPIC_DEST_LOGICAL   (1 << 11)
#define IOAPIC_DELIVERY_MODE_SHIFT 8
#define IOAPIC_DELIVERY_FIXED   0
#define IOAPIC_DELIVERY_LOWPRI  1
#define IOAPIC_DELIVERY_SMI     2
#define IOAPIC_DELIVERY_NMI     4
#define IOAPIC_DELIVERY_INIT    5
#define IOAPIC_DELIVERY_EXTINT  7

/* Initialize local APIC. Returns 0 on success. */
int lapic_init(void);

/* Initialize I/O APIC at given address */
void ioapic_init(uint32_t ioapic_addr);

/* Start the periodic local APIC timer at the requested rate.
 * Returns 0 on success, -1 when calibration fails. */
int lapic_timer_init(uint32_t hz);

/* Mask the local APIC timer. */
void lapic_timer_stop(void);

/* Send EOI to the local APIC. */
void lapic_eoi(void);

/* Enable/disable interrupts via TPR */
void lapic_set_tpr(uint8_t tpr);
uint8_t lapic_get_tpr(void);

/* Send IPI */
void lapic_send_ipi(uint32_t apic_id, uint8_t vector, uint8_t delivery_mode);

/* Get IOAPIC base address */
volatile uint32_t* ioapic_get_base(void);

#endif /* _APIC_H */
