#ifndef _ARCH_MSR_H
#define _ARCH_MSR_H

#include <stdint.h>

/* Model-Specific Registers (MSR) */

/* MSR indices */
#define MSR_IA32_P5_MC_ADDR        0x000
#define MSR_IA32_P5_MC_TYPE        0x001
#define MSR_IA32_MONITOR_FILTER    0x006
#define MSR_IA32_TIME_STAMP_COUNTER 0x010
#define MSR_IA32_PLATFORM_ID       0x017
#define MSR_IA32_APIC_BASE         0x01B
#define MSR_IA32_EBL_CR_POWERON    0x02A
#define MSR_IA32_DEBUG_CTL         0x1D9
#define MSR_IA32_LASTBRANCH_0      0x1DB
#define MSR_IA32_LASTBRANCH_1      0x1DC
#define MSR_IA32_LASTBRANCH_2      0x1DD
#define MSR_IA32_LASTBRANCH_3      0x1DE
#define MSR_IA32_MC0_CTL           0x400
#define MSR_IA32_MC0_STATUS        0x401
#define MSR_IA32_MC0_ADDR          0x402
#define MSR_IA32_MC0_MISC          0x403

/* Syscall MSRs (AMD64/Intel 64) */
#define MSR_EFER                  0xC0000080
#define MSR_STAR                  0xC0000081
#define MSR_LSTAR                 0xC0000082
#define MSR_CSTAR                 0xC0000083
#define MSR_SYSCALL_MASK          0xC0000084

/* EFER bits */
#define EFER_SCE                  (1ULL << 0)   /* Syscall enable */
#define EFER_LME                  (1ULL << 8)   /* Long mode enable */
#define EFER_LMA                  (1ULL << 10)  /* Long mode active */
#define EFER_NXE                  (1ULL << 11)  /* No-execute enable */
#define EFER_SVME                 (1ULL << 12)  /* SVM enable */
#define EFER_LMSLE                (1ULL << 13)  /* Long mode segment limit enable */
#define EFER_FFXSR                (1ULL << 14)  /* Fast FXSAVE/FXRSTOR */
#define EFER_TCE                  (1ULL << 15)  /* Translation cache extension */

/* STAR register layout */
#define STAR_SYSCALL_CS_SHIFT     32
#define STAR_SYSCALL_SS_SHIFT     48

/* Read/write MSR */
static inline uint64_t rdmsr(uint32_t msr) {
    uint32_t lo, hi;
    __asm__ __volatile__("rdmsr"
        : "=a"(lo), "=d"(hi)
        : "c"(msr)
    );
    return ((uint64_t)hi << 32) | lo;
}

static inline void wrmsr(uint32_t msr, uint64_t val) {
    uint32_t lo = (uint32_t)val;
    uint32_t hi = (uint32_t)(val >> 32);
    __asm__ __volatile__("wrmsr"
        :: "c"(msr), "a"(lo), "d"(hi)
    );
}

/* CR0 bits */
#define CR0_PE        (1ULL << 0)   /* Protection Enable */
#define CR0_MP        (1ULL << 1)   /* Monitor Coprocessor */
#define CR0_EM        (1ULL << 2)   /* Emulation */
#define CR0_TS        (1ULL << 3)   /* Task Switched */
#define CR0_ET        (1ULL << 4)   /* Extension Type */
#define CR0_NE        (1ULL << 5)   /* Numeric Error */
#define CR0_WP        (1ULL << 16)  /* Write Protect */
#define CR0_AM        (1ULL << 18)  /* Alignment Mask */
#define CR0_NW        (1ULL << 29)  /* Not Write-through */
#define CR0_CD        (1ULL << 30)  /* Cache Disable */
#define CR0_PG        (1ULL << 31)  /* Paging Enable */

/* CR4 bits */
#define CR4_VME       (1ULL << 0)   /* Virtual-8086 Mode Extensions */
#define CR4_PVI       (1ULL << 1)   /* Protected-Mode Virtual Interrupts */
#define CR4_TSD       (1ULL << 2)   /* Time Stamp Disable */
#define CR4_DE        (1ULL << 3)   /* Debugging Extensions */
#define CR4_PSE       (1ULL << 4)   /* Page Size Extensions */
#define CR4_PAE       (1ULL << 5)   /* Physical Address Extension */
#define CR4_MCE       (1ULL << 6)   /* Machine Check Exception */
#define CR4_PGE       (1ULL << 7)   /* Page Global Enable */
#define CR4_PCE       (1ULL << 8)   /* Performance Monitoring Counter Enable */
#define CR4_OSFXSR    (1ULL << 9)   /* OS FXSAVE/FXRSTOR Support */
#define CR4_OSXMMEXCPT (1ULL << 10) /* OS Unmasked SIMD Exception Support */
#define CR4_UMIP      (1ULL << 11)  /* User-Mode Instruction Prevention */
#define CR4_LA57      (1ULL << 12)  /* 5-Level Paging */
#define CR4_VMXE      (1ULL << 13)  /* VMX Enable */
#define CR4_SMXE      (1ULL << 14)  /* SMX Enable */
#define CR4_FSGSBASE  (1ULL << 16)  /* FS/GS Base Enable */
#define CR4_PCIDE     (1ULL << 17)  /* PCID Enable */
#define CR4_OSXSAVE   (1ULL << 18)  /* XSAVE Enable */
#define CR4_SMEP      (1ULL << 20)  /* Supervisor Mode Execution Prevention */
#define CR4_SMAP      (1ULL << 21)  /* Supervisor Mode Access Prevention */
#define CR4_PKE       (1ULL << 22)  /* Protection Key Enable */
#define CR4_CET       (1ULL << 23)  /* Control-flow Enforcement Technology */

static inline uint64_t read_cr0(void) {
    uint64_t val;
    __asm__ __volatile__("mov %%cr0, %0" : "=r"(val));
    return val;
}

static inline void write_cr0(uint64_t val) {
    __asm__ __volatile__("mov %0, %%cr0" :: "r"(val));
}

static inline uint64_t read_cr3(void) {
    uint64_t val;
    __asm__ __volatile__("mov %%cr3, %0" : "=r"(val));
    return val;
}

static inline void write_cr3(uint64_t val) {
    __asm__ __volatile__("mov %0, %%cr3" :: "r"(val));
}

static inline uint64_t read_cr4(void) {
    uint64_t val;
    __asm__ __volatile__("mov %%cr4, %0" : "=r"(val));
    return val;
}

static inline void write_cr4(uint64_t val) {
    __asm__ __volatile__("mov %0, %%cr4" :: "r"(val));
}

#endif