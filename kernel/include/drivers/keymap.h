#ifndef _KEYMAP_H
#define _KEYMAP_H

#include <stdint.h>

/* Runtime-selectable keyboard layouts.
 *
 * Both input paths translate through this module, so the shell `keymap`
 * command switches the PS/2 keyboard and any USB HID keyboard together:
 *   - PS/2 scan code set 1 (the release bit is cleared by the driver),
 *   - USB HID usage IDs on usage page 0x07, which identify physical key
 *     positions and are therefore layout-independent.
 *
 * The console font is 8-bit ASCII, so characters that have no ASCII glyph are
 * mapped to their ASCII base letter (é/è -> e, à -> a, ç -> c, ù -> u) or to 0
 * when there is no sensible fallback (², µ, £, °, §, ¨). AltGr produces the
 * printable characters the French layout puts on the number row (@, #, {, ...).
 */

typedef enum {
    KEYMAP_US = 0,
    KEYMAP_FR = 1,
    KEYMAP_COUNT
} keymap_id_t;

/* Select the default layout (US). Called from keyboard_init(). */
void keymap_init(void);

keymap_id_t keymap_current(void);

/* Short identifier ("us", "fr") and human-readable label. */
const char* keymap_name(keymap_id_t id);
const char* keymap_label(keymap_id_t id);

/* Accepts "us"/"qwerty"/"en" and "fr"/"azerty"/"french" (case-insensitive).
 * Returns 0 on success and -1 for an unknown name. */
int keymap_set_by_name(const char* name);

/* Translate a PS/2 set-1 make code to a character; 0 means "no character". */
char keymap_ps2_char(uint8_t scancode, int shift, int altgr);

/* Translate a USB HID keyboard usage ID to a character; 0 means "no
 * character". */
char keymap_hid_char(uint8_t usage, int shift, int altgr);

#endif
