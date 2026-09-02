#ifndef KERNEL_PIC_H
#define KERNEL_PIC_H

#include <stdint.h>

/* Remap PIC master/slave to the given vector offsets (usually 0x20, 0x28) */
void pic_remap(uint8_t master_offset, uint8_t slave_offset);

/* Read current masks from PICs (master, slave) */
void pic_get_masks(uint8_t *master_mask, uint8_t *slave_mask);

/* Set masks on PICs (master, slave) */
void pic_set_masks(uint8_t master_mask, uint8_t slave_mask);

#endif
