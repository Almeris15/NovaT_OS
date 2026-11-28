#ifndef _USBMSC_H
#define _USBMSC_H

#include <stdint.h>

/*
 * USB mass-storage class driver: bulk-only transport over SCSI (K2b).
 *
 * The xHCI driver owns the controller, the bulk endpoints and the DMA
 * buffers. It hands this module a small transport interface; the module runs
 * the BOT command/status wrappers, the SCSI commands needed for a disk, and
 * registers the result with the block layer as `usb0`, `usb1`, ...
 *
 * All transfers are synchronous and single-threaded, matching the rest of the
 * polled USB stack. `usbmsc_attach()` performs INQUIRY and READ CAPACITY
 * before returning, so a registered device has a usable geometry.
 */

typedef struct {
    void* ctx;
    /* Standard/class control request on EP0. Returns 0 on success. */
    int (*control)(void* ctx, uint8_t request_type, uint8_t request,
                   uint16_t value, uint16_t index, void* data, uint16_t length);
    /* Bulk transfer on `ep_addr`; returns the number of bytes transferred or
     * a negative value on failure. */
    int (*bulk)(void* ctx, uint8_t ep_addr, void* data, uint32_t length);
} usb_msc_transport_t;

/* Attach one BOT/SCSI interface. Returns an opaque device handle on success
 * (after the block device is registered), or NULL on failure. */
void* usbmsc_attach(const usb_msc_transport_t* transport, uint8_t interface,
                    uint8_t ep_in, uint8_t ep_out);

/* Detach a previously attached device: invalidate its cache entries, remove
 * the block device and release the slot. Safe to call with NULL. */
void usbmsc_detach(void* handle);

/* Number of attached mass-storage devices. */
int usbmsc_device_count(void);

#endif /* _USBMSC_H */
