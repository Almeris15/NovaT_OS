#ifndef DRIVERS_E1000_H
#define DRIVERS_E1000_H

#include <stdint.h>

/*
 * Intel 8254x (e1000) PCI network adapter, as emulated by QEMU's `-device
 * e1000` (82540EM). The driver is polled: there is no interrupt handler, so
 * callers drain the receive ring with e1000_receive().
 */

/* Probe the PCI bus and bring up the first supported adapter. Optional: a
 * machine without a NIC still boots. Returns 0 when a usable adapter is ready,
 * -1 otherwise. */
int e1000_init(void);

int e1000_present(void);
int e1000_link_up(void);

/* Copy the 6-byte station address. Returns NULL when no adapter is present. */
const uint8_t* e1000_mac(void);

/* Transmit one Ethernet frame (without CRC; the device appends it). */
int e1000_send(const void* frame, uint16_t len);

/* Poll one received frame. Returns 1 and sets *out_len when a frame was copied,
 * 0 when the ring is empty, and -1 on an oversized/errored descriptor. */
int e1000_receive(void* frame, uint16_t cap, uint16_t* out_len);

/* Counters for diagnostics. */
uint64_t e1000_rx_frames(void);
uint64_t e1000_tx_frames(void);
uint64_t e1000_rx_errors(void);
uint64_t e1000_tx_errors(void);

#endif
