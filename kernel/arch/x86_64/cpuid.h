#ifndef _CPUID_H
#define _CPUID_H

#include <stdint.h>

/* CPUID register result structure */
typedef struct {
    uint32_t eax;
    uint32_t ebx;
    uint32_t ecx;
    uint32_t edx;
} cpuid_regs_t;

/* Execute CPUID instruction */
static inline void cpuid(uint32_t leaf, cpuid_regs_t* regs) {
    /* Phase 1 stub: return minimal info */
    (void)leaf;
    regs->eax = 0;
    regs->ebx = 0;
    regs->ecx = 0;
    regs->edx = 0;
}

#endif /* _CPUID_H */