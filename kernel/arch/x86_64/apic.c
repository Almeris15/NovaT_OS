/* Local APIC and I/O APIC initialization (xAPIC MMIO mode).
 *
 * Milestone 4: real APIC support. The local APIC base address is read from
 * the IA32_APIC_BASE MSR and the local APIC is enabled through its SVR.
 * IRQs are still delivered through the PIC at this stage, so the LINT0/LINT1
 * LVT entries and all I/O APIC redirection table entries are left masked.
 */

#include <arch/x86_64/apic.h>
#include <drivers/serial.h>

#include <stdint.h>

/* Interrupt vector delivered by the local APIC timer. An IDT entry for this
 * vector must be registered before the timer interrupt can be handled. */
#define APIC_TIMER_VECTOR 0xF0

/* PIT channel 0 is reprogrammed to the exact state drivers/timer.c expects
 * (mode 2 rate generator, divisor 11932, ~100 Hz), so calibration never
 * disturbs the PIT-based timer. */
#define PIT_CHANNEL0    0x40
#define PIT_COMMAND     0x43
#define PIT_FREQUENCY   1193182UL   /* 8253/8254 oscillator frequency in Hz */
#define PIT_DIVISOR     11932       /* divisor used by timer_init() */

/* Local APIC MMIO base. Defaults to the usual address until lapic_init()
 * reads the IA32_APIC_BASE MSR and relocates to the real address. */
static volatile uint32_t *lapic_base = (volatile uint32_t *)APIC_BASE_DEFAULT;

static inline void lapic_write(uint32_t reg, uint32_t val) {
    *(volatile uint32_t *)((uintptr_t)lapic_base + reg) = val;
}

static inline uint32_t lapic_read(uint32_t reg) {
    return *(volatile uint32_t *)((uintptr_t)lapic_base + reg);
}

/* I/O APIC MMIO read/write */
static inline void ioapic_write(uint32_t reg, uint32_t val) {
    *(volatile uint32_t *)((uintptr_t)ioapic_base + IOAPIC_REGSEL) = reg;
    *(volatile uint32_t *)((uintptr_t)ioapic_base + IOAPIC_WINDOW) = val;
}

static inline uint32_t ioapic_read(uint32_t reg) {
    *(volatile uint32_t *)((uintptr_t)ioapic_base + IOAPIC_REGSEL) = reg;
    return *(volatile uint32_t *)((uintptr_t)ioapic_base + IOAPIC_WINDOW);
}

static inline void outb(uint16_t port, uint8_t value) {
    __asm__ __volatile__("outb %0, %1" : : "a"(value), "Nd"(port));
}

static inline uint8_t inb(uint16_t port) {
    uint8_t value;
    __asm__ __volatile__("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

/* Latch and return the 16-bit PIT channel 0 counter. */
static inline uint16_t pit_channel0_read(void) {
    outb(PIT_COMMAND, (uint8_t)0x00);   /* latch channel 0 counter */
    return (uint16_t)((uint16_t)inb(PIT_CHANNEL0) |
                      ((uint16_t)inb(PIT_CHANNEL0) << 8));
}

/* Calibrate the local APIC timer bus frequency against PIT channel 0.
 * Returns the frequency in Hz, or a conservative estimate on failure. */
static uint32_t calibrate_apic_timer_freq(void) {
    /* Program PIT channel 0 identically to drivers/timer.c timer_init():
     * channel 0, lobyte/hibyte, mode 2 (rate generator), binary. */
    outb(PIT_COMMAND, (uint8_t)0x34);
    outb(PIT_CHANNEL0, (uint8_t)(PIT_DIVISOR & 0xFF));
    outb(PIT_CHANNEL0, (uint8_t)((PIT_DIVISOR >> 8) & 0xFF));

    /* Run the APIC timer in one-shot mode, masked, with the maximum
     * initial count so its current counter counts down at bus frequency. */
    lapic_write(APIC_TIMER_DIV, APIC_DIV_1);
    lapic_write(APIC_LVT_TIMER, APIC_TIMER_VECTOR |
                    (APIC_TIMER_ONESHOT << 17) | APIC_LVT_MASK);
    lapic_write(APIC_TIMER_INIT, 0xFFFFFFFFU);

    /* Measure how many APIC timer ticks elapse while the PIT counter
     * advances by at least half a divisor (~5 ms at ~100 Hz). The 16-bit
     * subtraction handles counter wraparound automatically. */
    uint16_t pit_start = pit_channel0_read();
    uint32_t apic_start = lapic_read(APIC_TIMER_CURRENT);
    uint16_t pit_now;
    do {
        pit_now = pit_channel0_read();
    } while ((uint16_t)(pit_start - pit_now) < (uint16_t)(PIT_DIVISOR / 2));
    uint32_t apic_end = lapic_read(APIC_TIMER_CURRENT);

    uint32_t pit_elapsed = (uint16_t)(pit_start - pit_now);
    uint32_t apic_elapsed = apic_start - apic_end;

    if (pit_elapsed == 0 || apic_elapsed == 0) {
        return (uint32_t)PIT_FREQUENCY;   /* calibration failed: best guess */
    }
    return (uint32_t)((uint64_t)apic_elapsed * PIT_FREQUENCY / pit_elapsed);
}

void lapic_init(void) {
    /* Read the actual local APIC base address from the IA32_APIC_BASE MSR. */
    uint64_t apic_base_msr = rdmsr(MSR_IA32_APIC_BASE);
    lapic_base = (volatile uint32_t *)(uintptr_t)(apic_base_msr & 0xFFFFF000ULL);

    /* Enable the local APIC: the xAPIC enable bit is bit 8 of the SVR. */
    lapic_write(APIC_SVR, lapic_read(APIC_SVR) | APIC_SVR_ENABLE);

    /* Set TPR to 0 so the local APIC accepts all interrupts. */
    lapic_write(APIC_TPR, 0);

    /* IRQs are still delivered via the PIC, so mask the LINT0/LINT1 LVT
     * entries (INTR and NMI respectively). */
    lapic_write(APIC_LVT_LINT0, lapic_read(APIC_LVT_LINT0) | APIC_LVT_MASK);
    lapic_write(APIC_LVT_LINT1, lapic_read(APIC_LVT_LINT1) | APIC_LVT_MASK);

    serial_printf("Local APIC enabled at 0x%lx\n", (uintptr_t)lapic_base);
}

/* I/O APIC MMIO base address (declared extern in apic.h). */
volatile uint32_t *ioapic_base;

void ioapic_init(uint32_t ioapic_addr) {
    ioapic_base = (volatile uint32_t *)(uintptr_t)ioapic_addr;

    /* The version register holds the number of redirection table entries
     * minus one in bits 16:23. */
    uint32_t version = ioapic_read(IOAPIC_VERSION);
    uint32_t entries = ((version >> 16) & 0xFF) + 1;

    /* Mask every redirection table entry; IRQs are delivered via the PIC. */
    for (uint32_t i = 0; i < entries; i++) {
        uint32_t lo = ioapic_read(IOAPIC_REDTBL(i));
        uint32_t hi = ioapic_read(IOAPIC_REDTBL(i) + 1);
        lo |= IOAPIC_INT_MASK;
        ioapic_write(IOAPIC_REDTBL(i), lo);
        ioapic_write(IOAPIC_REDTBL(i) + 1, hi);
    }

    serial_printf("IOAPIC initialized at 0x%lx with %u entries\n",
                  (uintptr_t)ioapic_base, entries);
}

void lapic_timer_init(uint32_t hz) {
    uint32_t apic_freq = calibrate_apic_timer_freq();

    /* Timer bus frequency divided by the requested interrupt rate, with the
     * divide configuration register set to divide by 1. */
    uint32_t initial_count = apic_freq / hz;
    if (initial_count == 0) {
        initial_count = 1;
    }

    lapic_write(APIC_TIMER_DIV, APIC_DIV_1);
    lapic_write(APIC_LVT_TIMER, APIC_TIMER_VECTOR |
                    (APIC_TIMER_PERIODIC << 17));
    lapic_write(APIC_TIMER_INIT, initial_count);

    serial_printf("APIC timer initialized at %u Hz\n", hz);
}
