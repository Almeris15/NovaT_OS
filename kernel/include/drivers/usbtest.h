#ifndef _USBTEST_H
#define _USBTEST_H

/* K2b xHCI self-test. Compiled only when USB_TEST=1 and called from the boot
 * path in that profile. Markers are asserted by scripts/shell/usb-test.sh. */
void usbtest_run(void);

#endif /* _USBTEST_H */
