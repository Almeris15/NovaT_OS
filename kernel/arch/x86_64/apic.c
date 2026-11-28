/* Local APIC and I/O APIC initialization (xAPIC MMIO mode).
 *
 * The local APIC base address is read from the IA32_APIC_BASE MSR and the
 * local APIC is enabled through its SVR. The 8259 PIC remains the interrupt
 * source for legacy devices (keyboard) through LINT0 virtual-wire mode; on
 * q35 the local APIC timer drives the scheduler tick. I/O APIC redirection
 * table entries stay masked until a future milestone routes devices there.
 */

#include <arch/x86_64/apic.h>
#include <drivers/serial.h>

#include <stdint.h>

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
 * Returns the frequency in Hz, or 0 when calibration fails. */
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
     * subtraction handles counter wraparound automatically. The bounded
     * spin prevents a hang if the PIT is absent or not ticking. */
    uint16_t pit_start = pit_channel0_read();
    uint32_t apic_start = lapic_read(APIC_TIMER_CURRENT);
    uint16_t pit_now;
    uint32_t guard = 0;
    do {
        pit_now = pit_channel0_read();
        if (++guard > 5000000U) {
            lapic_timer_stop();
            return 0;
        }
    } while ((uint16_t)(pit_start - pit_now) < (uint16_t)(PIT_DIVISOR / 2));
    uint32_t apic_end = lapic_read(APIC_TIMER_CURRENT);

    lapic_timer_stop();

    uint32_t pit_elapsed = (uint16_t)(pit_start - pit_now);
    uint32_t apic_elapsed = apic_start - apic_end;

    if (pit_elapsed == 0 || apic_elapsed == 0) {
        return 0;   /* calibration failed */
    }
    return (uint32_t)((uint64_t)apic_elapsed * PIT_FREQUENCY / pit_elapsed);
}

int lapic_init(void) {
    /* Read the actual local APIC base address from the IA32_APIC_BASE MSR. */
    uint64_t apic_base_msr = rdmsr(MSR_IA32_APIC_BASE);
    uint64_t base = apic_base_msr & 0xFFFFF000ULL;
    if (base == 0) {
        serial_puts("[apic] local APIC base is zero; APIC unavailable\n");
        return -1;
    }
    lapic_base = (volatile uint32_t *)(uintptr_t)base;

    /* Ensure the global APIC enable bit (bit 11) is set. */
    if (!(apic_base_msr & (1ULL << 11))) {
        wrmsr(MSR_IA32_APIC_BASE, apic_base_msr | (1ULL << 11));
    }

    /* Enable the local APIC. The low six bits of the SVR select the
     * spurious vector; 0xFF is the architectural default and has an IDT
     * entry that logs and ignores it. */
    lapic_write(APIC_SVR, APIC_SVR_ENABLE | APIC_SPURIOUS_VECTOR);

    /* Set TPR to 0 so the local APIC accepts all interrupts. */
    lapic_write(APIC_TPR, 0);

    /* Keep the 8259 PIC functional through the LINT0 ExtINT path: this is
     * the virtual-wire mode QEMU provides on both pc and q35. LINT1 stays
     * as NMI. Masking LINT0 would silently drop every PIC interrupt. */
    lapic_write(APIC_LVT_LINT0, APIC_DELIVERY_EXTINT << APIC_LVT_DELIVERY_SHIFT);
    lapic_write(APIC_LVT_LINT1, APIC_DELIVERY_NMI << APIC_LVT_DELIVERY_SHIFT);

    /* Mask the timer until lapic_timer_init() succeeds. */
    lapic_timer_stop();

    serial_printf("[apic] local APIC enabled at %lx\n", (uintptr_t)lapic_base);
    return 0;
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

int lapic_timer_init(uint32_t hz) {
    if (hz == 0) {
        return -1;
    }

    uint32_t apic_freq = calibrate_apic_timer_freq();
    if (apic_freq == 0) {
        serial_puts("[apic] timer calibration failed; keeping the PIT\n");
        return -1;
    }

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

    serial_printf("[apic] timer initialized at %u Hz (bus %u Hz, count %u)\n",
                  hz, apic_freq, initial_count);
    return 0;
}

void lapic_timer_stop(void) {
    lapic_write(APIC_TIMER_INIT, 0);
    lapic_write(APIC_LVT_TIMER, lapic_read(APIC_LVT_TIMER) | APIC_LVT_MASK);
}

void lapic_eoi(void) {
    lapic_write(APIC_EOI, 0);
}
