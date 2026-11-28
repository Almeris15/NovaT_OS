#ifndef _TSS_H
#define _TSS_H

#include <stdint.h>

/* Initialize the TSS and related GDT descriptor. */
void tss_init(void);

/* Set the privileged stack (RSP0) used when the CPU transitions from ring3->ring0 */
void tss_set_rsp0(uint64_t rsp0);

#endif
