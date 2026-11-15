#ifndef _APIC_H
#define _APIC_H

#include <stdint.h>

/* APIC register offsets (xAPIC MMIO) */
#define APIC_ID       0x0020  /* Local APIC ID register */
#define APIC_VERSION  0x0030  /* Local APIC Version register */
#define APIC_TPR      0x0080  /* Task Priority Register */
#define APIC_EOI      0x00B0  /* End of Interrupt Register */
#define APIC_LVT_TIMER 0x0320 /* LVT Timer Register */
#define APIC_INIT_CR  0x0300  /* Interrupt Command Register */

/* Read an APIC register (MMIO) */
static inline uint32_t apic_read(uint32_t reg) {
    /* Phase 1 stub: APIC not yet initialized, return 0 */
    (void)reg;
    return 0;
}

/* Write an APIC register (MMIO) */
static inline void apic_write(uint32_t reg, uint32_t val) {
    /* Phase 1 stub: APIC not yet initialized */
    (void)reg;
    (void)val;
}

/* Send EOI to local APIC */
static inline void apic_eoi(void) {
    apic_write(APIC_EOI, 0);
}

#endif /* _APIC_H */