#include <arch/x86_64/pic.h>

static inline void outb(uint16_t port, uint8_t value) {
    __asm__ __volatile__("outb %0, %1" : : "a" (value), "Nd" (port));
}

static inline uint8_t inb(uint16_t port) {
    uint8_t value;
    __asm__ __volatile__("inb %1, %0" : "=a" (value) : "Nd" (port));
    return value;
}

void pic_get_masks(uint8_t *master_mask, uint8_t *slave_mask) {
    if (master_mask) *master_mask = inb(0x21);
    if (slave_mask)  *slave_mask  = inb(0xA1);
}

void pic_set_masks(uint8_t master_mask, uint8_t slave_mask) {
    outb(0x21, master_mask);
    outb(0xA1, slave_mask);
}

/* Remap PICs to specified vector offsets.
 * Typical usage: pic_remap(0x20, 0x28);
 */
void pic_remap(uint8_t master_offset, uint8_t slave_offset) {
    uint8_t a1 = inb(0x21);
    uint8_t a2 = inb(0xA1);

    /* Start init in cascade mode */
    outb(0x20, 0x11);
    outb(0xA0, 0x11);

    /* Set vector offsets */
    outb(0x21, master_offset);
    outb(0xA1, slave_offset);

    /* Tell master/slave about wiring: master has slave on IRQ2 (0x04), slave identity (0x02) */
    outb(0x21, 0x04);
    outb(0xA1, 0x02);

    /* Set 8086/88 (MCS-80/85) mode */
    outb(0x21, 0x01);
    outb(0xA1, 0x01);

    /* Restore saved masks */
    outb(0x21, a1);
    outb(0xA1, a2);
}
