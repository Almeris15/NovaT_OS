#ifndef _ARCH_APIC_H
#define _ARCH_APIC_H

#include <stdint.h>
#include <arch/x86_64/msr.h>

/* Local APIC (xAPIC/x2APIC) */

/* APIC base address (default) */
#define APIC_BASE_MSR       0x1B
#define APIC_BASE_DEFAULT   0xFEE00000

/* APIC register offsets (xAPIC) */
#define APIC_ID             0x020
#define APIC_VERSION        0x030
#define APIC_TPR            0x080
#define APIC_APR            0x090
#define APIC_PPR            0x0A0
#define APIC_EOI            0x0B0
#define APIC_RRR            0x0C0
#define APIC_LDR            0x0D0
#define APIC_DFR            0x0E0
#define APIC_SVR            0x0F0
#define APIC_ISR            0x100
#define APIC_TMR            0x180
#define APIC_IRR            0x200
#define APIC_ESR            0x280
#define APIC_ICR_LOW        0x300
#define APIC_ICR_HIGH       0x310
#define APIC_LVT_TIMER      0x320
#define APIC_LVT_THERMAL    0x330
#define APIC_LVT_PERF       0x340
#define APIC_LVT_LINT0      0x350
#define APIC_LVT_LINT1      0x360
#define APIC_LVT_ERROR      0x370
#define APIC_TIMER_INIT     0x380
#define APIC_TIMER_CURRENT  0x390
#define APIC_TIMER_DIV      0x3E0

/* SVR bits */
#define APIC_SVR_ENABLE     (1 << 8)
#define APIC_SVR_FOCUS      (1 << 9)

/* ICR delivery modes */
#define APIC_DELIVERY_FIXED     0
#define APIC_DELIVERY_LOWPRI    1
#define APIC_DELIVERY_SMI       2
#define APIC_DELIVERY_NMI       4
#define APIC_DELIVERY_INIT      5
#define APIC_DELIVERY_STARTUP   6
#define APIC_DELIVERY_EXTINT    7

/* ICR destination modes */
#define APIC_DEST_PHYSICAL   0
#define APIC_DEST_LOGICAL    1

/* ICR levels */
#define APIC_LEVEL_DEASSERT  0
#define APIC_LEVEL_ASSERT    1

/* ICR trigger modes */
#define APIC_TRIGGER_EDGE    0
#define APIC_TRIGGER_LEVEL   1

/* LVT timer modes */
#define APIC_TIMER_ONESHOT   0
#define APIC_TIMER_PERIODIC  1
#define APIC_TIMER_TSC       2

/* LVT mask */
#define APIC_LVT_MASK        (1 << 16)

/* Timer divide values */
#define APIC_DIV_1       0xB
#define APIC_DIV_2       0x0
#define APIC_DIV_4       0x1
#define APIC_DIV_8       0x2
#define APIC_DIV_16      0x3
#define APIC_DIV_32      0x4
#define APIC_DIV_64      0x5
#define APIC_DIV_128     0x6

/* x2APIC MSRs */
#define MSR_IA32_X2APIC_BASE     0x800
#define MSR_IA32_X2APIC_ID       0x802
#define MSR_IA32_X2APIC_VERSION  0x803
#define MSR_IA32_X2APIC_TPR      0x808
#define MSR_IA32_X2APIC_PPR      0x80A
#define MSR_IA32_X2APIC_EOI      0x80B
#define MSR_IA32_X2APIC_LDR      0x80D
#define MSR_IA32_X2APIC_SVR      0x80F
#define MSR_IA32_X2APIC_ISR0     0x810
#define MSR_IA32_X2APIC_TMR0     0x818
#define MSR_IA32_X2APIC_IRR0     0x820
#define MSR_IA32_X2APIC_ESR      0x828
#define MSR_IA32_X2APIC_ICR      0x830
#define MSR_IA32_X2APIC_LVT_TIMER 0x832
#define MSR_IA32_X2APIC_LVT_THERMAL 0x833
#define MSR_IA32_X2APIC_LVT_PERF 0x834
#define MSR_IA32_X2APIC_LVT_LINT0 0x835
#define MSR_IA32_X2APIC_LVT_LINT1 0x836
#define MSR_IA32_X2APIC_LVT_ERROR 0x837
#define MSR_IA32_X2APIC_TIMER_INIT 0x838
#define MSR_IA32_X2APIC_TIMER_CUR 0x839
#define MSR_IA32_X2APIC_TIMER_DIV 0x83E

/* IOAPIC registers */
#define IOAPIC_REGSEL    0x00
#define IOAPIC_WINDOW    0x10
#define IOAPIC_EOI       0x40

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

/* I/O APIC base (typically 0xFEC00000) */
extern volatile uint32_t* ioapic_base;

/* Read/write an I/O APIC register through the index/data register pair. */
static inline uint32_t ioapic_read(uint32_t reg) {
    *(volatile uint32_t *)((uintptr_t)ioapic_base + IOAPIC_REGSEL) = reg;
    return *(volatile uint32_t *)((uintptr_t)ioapic_base + IOAPIC_WINDOW);
}

static inline void ioapic_write(uint32_t reg, uint32_t val) {
    *(volatile uint32_t *)((uintptr_t)ioapic_base + IOAPIC_REGSEL) = reg;
    *(volatile uint32_t *)((uintptr_t)ioapic_base + IOAPIC_WINDOW) = val;
}

/* APIC access functions */
static inline uint32_t apic_read(uint32_t reg) {
    return *(volatile uint32_t*)(APIC_BASE_DEFAULT + reg);
}

static inline void apic_write(uint32_t reg, uint32_t val) {
    *(volatile uint32_t*)(APIC_BASE_DEFAULT + reg) = val;
}

static inline void apic_eoi(void) {
    apic_write(APIC_EOI, 0);
}

/* Initialize local APIC */
void lapic_init(void);

/* Initialize I/O APIC at the given MMIO base address */
void ioapic_init(uint32_t ioapic_addr);

/* Send IPI */
void lapic_send_ipi(uint32_t apic_id, uint8_t vector, uint8_t delivery_mode);

/* Setup timer */
void lapic_timer_init(uint32_t hz);

/* Enable/disable interrupts via TPR */
void lapic_set_tpr(uint8_t tpr);
uint8_t lapic_get_tpr(void);

#endif