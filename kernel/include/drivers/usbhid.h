#ifndef _USBHID_H
#define _USBHID_H

#include <stdint.h>

/*
 * USB HID keyboard translation (K2b).
 *
 * The xHCI driver owns the interrupt-IN endpoint and hands each completed
 * report to this module. Boot-protocol keyboards use the fixed 8-byte layout;
 * report-protocol keyboards use the layout extracted from their report
 * descriptor. Either way the module keeps the previous key set, translates new
 * HID usages to ASCII, and injects the characters into the shared kernel
 * keyboard ring. It has no controller state.
 */

#define USBHID_BOOT_REPORT_SIZE 8

/* Absolute byte positions inside one input report. `report_id` is zero when
 * the descriptor does not use numbered reports. */
typedef struct {
    uint8_t report_id;
    uint8_t report_length;     /* total bytes, including the ID byte */
    uint8_t data_offset;       /* 1 with a report ID, otherwise 0 */
    uint8_t modifier_offset;
    uint8_t key_offset;
    uint8_t key_count;         /* key slots in the array */
} usbhid_report_layout_t;

/* Forget any keys held in the previous report. Called once per keyboard. */
void usbhid_reset(void);

/* Parse a HID report descriptor and extract the keyboard input layout. Returns
 * 0 when a usable modifier byte and key array were found. */
int usbhid_parse_report_descriptor(const uint8_t* desc, uint16_t length,
                                   usbhid_report_layout_t* out);

/* Translate one report using an explicit layout. Reports shorter than the
 * layout requires are ignored. */
void usbhid_handle_report(const usbhid_report_layout_t* layout,
                          const uint8_t* report, uint16_t length);

/* Translate one 8-byte boot-protocol report (modifiers, reserved, six key
 * usage IDs). Keys that were not present in the previous report are treated
 * as new presses and injected. Lengths shorter than the boot report are
 * ignored. */
void usbhid_handle_boot_report(const uint8_t* report, uint16_t length);

#endif /* _USBHID_H */
