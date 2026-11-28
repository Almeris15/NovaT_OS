#ifndef _ARCH_CPUID_H
#define _ARCH_CPUID_H

#include <stdint.h>

/* CPUID feature detection */

typedef struct {
    uint32_t eax, ebx, ecx, edx;
} cpuid_regs_t;

/* Basic CPUID */
static inline void cpuid(uint32_t leaf, cpuid_regs_t* out) {
    __asm__ __volatile__("cpuid"
        : "=a"(out->eax), "=b"(out->ebx), "=c"(out->ecx), "=d"(out->edx)
        : "a"(leaf), "c"(0)
    );
}

static inline void cpuid_ex(uint32_t leaf, uint32_t subleaf, cpuid_regs_t* out) {
    __asm__ __volatile__("cpuid"
        : "=a"(out->eax), "=b"(out->ebx), "=c"(out->ecx), "=d"(out->edx)
        : "a"(leaf), "c"(subleaf)
    );
}

/* Feature bits (EDX) */
#define CPUID_FPU       (1 << 0)
#define CPUID_VME       (1 << 1)
#define CPUID_DE        (1 << 2)
#define CPUID_PSE       (1 << 3)
#define CPUID_TSC       (1 << 4)
#define CPUID_MSR       (1 << 5)
#define CPUID_PAE       (1 << 6)
#define CPUID_MCE       (1 << 7)
#define CPUID_CX8       (1 << 8)
#define CPUID_APIC      (1 << 9)
#define CPUID_SEP       (1 << 11)
#define CPUID_MTRR      (1 << 12)
#define CPUID_PGE       (1 << 13)
#define CPUID_MCA       (1 << 14)
#define CPUID_CMOV      (1 << 15)
#define CPUID_PAT       (1 << 16)
#define CPUID_PSE36     (1 << 17)
#define CPUID_PSN       (1 << 18)
#define CPUID_CLFLUSH   (1 << 19)
#define CPUID_DS        (1 << 21)
#define CPUID_ACPI      (1 << 22)
#define CPUID_MMX       (1 << 23)
#define CPUID_FXSR      (1 << 24)
#define CPUID_SSE       (1 << 25)
#define CPUID_SSE2      (1 << 26)
#define CPUID_SS        (1 << 27)
#define CPUID_HTT       (1 << 28)
#define CPUID_TM        (1 << 29)
#define CPUID_PBE       (1 << 31)

/* Feature bits (ECX) */
#define CPUID_SSE3      (1 << 0)
#define CPUID_PCLMUL    (1 << 1)
#define CPUID_DTES64    (1 << 2)
#define CPUID_MONITOR   (1 << 3)
#define CPUID_DS_CPL    (1 << 4)
#define CPUID_VMX       (1 << 5)
#define CPUID_SMX       (1 << 6)
#define CPUID_EST       (1 << 7)
#define CPUID_TM2       (1 << 8)
#define CPUID_SSSE3     (1 << 9)
#define CPUID_CID       (1 << 10)
#define CPUID_FMA       (1 << 12)
#define CPUID_CX16      (1 << 13)
#define CPUID_ETPRD     (1 << 14)
#define CPUID_PDCM      (1 << 15)
#define CPUID_PCID      (1 << 17)
#define CPUID_DCA       (1 << 18)
#define CPUID_SSE4_1    (1 << 19)
#define CPUID_SSE4_2    (1 << 20)
#define CPUID_X2APIC    (1 << 21)
#define CPUID_MOVBE     (1 << 22)
#define CPUID_POPCNT    (1 << 23)
#define CPUID_TSC_DEADLINE (1 << 24)
#define CPUID_AES       (1 << 25)
#define CPUID_XSAVE     (1 << 26)
#define CPUID_OSXSAVE   (1 << 27)
#define CPUID_AVX       (1 << 28)
#define CPUID_F16C      (1 << 29)
#define CPUID_RDRAND    (1 << 30)
#define CPUID_HYPERVISOR (1 << 31)

/* Extended features (leaf 7, EBX) */
#define CPUID_FSGSBASE  (1 << 0)
#define CPUID_SGX       (1 << 2)
#define CPUID_BMI1      (1 << 3)
#define CPUID_HLE       (1 << 4)
#define CPUID_AVX2      (1 << 5)
#define CPUID_BMI2      (1 << 8)
#define CPUID_ERMS      (1 << 9)
#define CPUID_INVPCID   (1 << 10)
#define CPUID_RTM       (1 << 11)
#define CPUID_AVX512F   (1 << 16)
#define CPUID_SMEP      (1 << 7)    /* leaf 7, EBX */
#define CPUID_SMAP      (1 << 20)   /* leaf 7, EBX */

/* Check if feature is available */
static inline int cpuid_has_feature(uint32_t leaf, uint32_t bit) {
    cpuid_regs_t regs;
    cpuid(leaf, &regs);
    if (leaf == 1) return (regs.edx & bit) || (regs.ecx & bit);
    if (leaf == 7) return (regs.ebx & bit);
    return 0;
}

#endif