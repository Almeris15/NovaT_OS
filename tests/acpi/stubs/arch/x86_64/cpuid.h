#ifndef _ARCH_CPUID_H
#define _ARCH_CPUID_H

#include <stdint.h>

/* Host stub for the fixture test: report a fixed feature set instead of
 * executing CPUID so the test is deterministic on any build machine. */
typedef struct {
    uint32_t eax, ebx, ecx, edx;
} cpuid_regs_t;

static inline void cpuid(uint32_t leaf, cpuid_regs_t* out) {
    out->eax = 0;
    out->ebx = 0;
    out->ecx = (leaf == 1) ? (1u << 24) : 0; /* TSC deadline */
    out->edx = (leaf == 1) ? ((1u << 9) | (1u << 4)) : 0; /* APIC, TSC */
}

static inline void cpuid_ex(uint32_t leaf, uint32_t subleaf, cpuid_regs_t* out) {
    (void)subleaf;
    cpuid(leaf, out);
}

#define CPUID_TSC      (1 << 4)
#define CPUID_APIC     (1 << 9)
#define CPUID_TSC_DEADLINE (1 << 24)

static inline int cpuid_has_feature(uint32_t leaf, uint32_t bit) {
    cpuid_regs_t regs;
    cpuid(leaf, &regs);
    if (leaf == 1) return (regs.edx & bit) || (regs.ecx & bit);
    return 0;
}

#endif
