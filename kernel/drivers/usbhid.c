/* USB HID keyboard translation (K2b).
 *
 * The xHCI driver reads input reports from the interrupt-IN endpoint and
 * passes them here. Boot-protocol keyboards use the fixed 8-byte report;
 * report-protocol keyboards are described by a HID report descriptor that this
 * module parses just far enough to find the modifier byte and the key array.
 *
 * A report only produces characters for keys that were not in the previous
 * report, then the characters are injected into the same ring the PS/2 driver
 * feeds. The shell therefore needs no USB-specific code.
 */
#include <drivers/keyboard.h>
#include <drivers/serial.h>
#include <drivers/usbhid.h>

/* Boot-report modifier bits (USB HID 1.11, appendix B.1). */
#define USBHID_MOD_LSHIFT 0x02u
#define USBHID_MOD_RSHIFT 0x20u

/* HID item prefix: bTag [7:4], bType [3:2], bSize [1:0]. */
#define HID_ITEM_TYPE_MAIN   0
#define HID_ITEM_TYPE_GLOBAL 1
#define HID_ITEM_TYPE_LOCAL  2

#define HID_MAIN_INPUT       0x8
#define HID_MAIN_OUTPUT      0x9
#define HID_MAIN_COLLECTION  0xA
#define HID_MAIN_END         0xC

#define HID_GLOBAL_USAGE_PAGE    0x0
#define HID_GLOBAL_REPORT_SIZE   0x7
#define HID_GLOBAL_REPORT_ID     0x8
#define HID_GLOBAL_REPORT_COUNT  0x9

#define HID_LOCAL_USAGE          0x0
#define HID_LOCAL_USAGE_MIN      0x1
#define HID_LOCAL_USAGE_MAX      0x2

#define HID_USAGE_PAGE_KEYBOARD  0x07

/* Last report's usage IDs, so held keys do not repeat on every report. */
static uint8_t previous_keys[8];

/* Translate a USB HID usage ID on usage page 0x07 (keyboard) to ASCII. The
 * kernel shell only needs the main typing block, Enter, Escape, Backspace and
 * Tab, so the keypad and media usages are intentionally omitted. */
static char hid_usage_to_ascii(uint8_t usage, int shift) {
    if (usage >= 0x04 && usage <= 0x1D) {  /* a-z */
        char ch = (char)('a' + (usage - 0x04));
        return shift ? (char)(ch - 'a' + 'A') : ch;
    }
    if (usage >= 0x1E && usage <= 0x27) {  /* 1-9 then 0 */
        static const char plain[11] = "1234567890";
        static const char shifted[11] = "!@#$%^&*()";
        return (shift ? shifted : plain)[usage - 0x1E];
    }

    switch (usage) {
        case 0x28: return '\n';              /* Enter */
        case 0x29: return 0x1B;              /* Escape */
        case 0x2A: return '\b';              /* Backspace */
        case 0x2B: return '\t';              /* Tab */
        case 0x2C: return ' ';               /* Space */
        case 0x2D: return shift ? '_' : '-';
        case 0x2E: return shift ? '+' : '=';
        case 0x2F: return shift ? '{' : '[';
        case 0x30: return shift ? '}' : ']';
        case 0x31: return shift ? '|' : '\\';
        case 0x32: return shift ? '~' : '#';
        case 0x33: return shift ? ':' : ';';
        case 0x34: return shift ? '"' : '\'';
        case 0x35: return shift ? '~' : '`';
        case 0x36: return shift ? '<' : ',';
        case 0x37: return shift ? '>' : '.';
        case 0x38: return shift ? '?' : '/';
        default: return 0;
    }
}

static void hid_inject_keys(const uint8_t* modifiers, const uint8_t* keys,
                            uint8_t key_count) {
    int shift = ((*modifiers) & (USBHID_MOD_LSHIFT | USBHID_MOD_RSHIFT)) != 0;

    for (uint8_t i = 0; i < key_count; i++) {
        uint8_t usage = keys[i];
        if (usage == 0) continue;

        int held = 0;
        for (uint8_t j = 0; j < key_count; j++) {
            if (previous_keys[j] == usage) {
                held = 1;
                break;
            }
        }
        if (held) continue;

        char ch = hid_usage_to_ascii(usage, shift);
        if (ch == 0) continue;

        if (ch >= 32 && ch < 127) {
            serial_printf("[usbhid] key usage=%02x ascii='%c'\n", usage, ch);
        } else {
            serial_printf("[usbhid] key usage=%02x code=%02x\n", usage,
                          (unsigned int)(uint8_t)ch);
        }
        keyboard_inject_char(ch);
    }

    for (uint8_t i = 0; i < 8; i++) {
        previous_keys[i] = i < key_count ? keys[i] : 0;
    }
}

void usbhid_reset(void) {
    for (int i = 0; i < 8; i++) previous_keys[i] = 0;
}

int usbhid_parse_report_descriptor(const uint8_t* desc, uint16_t length,
                                   usbhid_report_layout_t* out) {
    if (!desc || !out || length < 3) return -1;
    for (unsigned int i = 0; i < sizeof(*out); i++) ((uint8_t*)out)[i] = 0;

    uint32_t usage_page = 0;
    uint32_t report_size = 0;
    uint32_t report_count = 0;
    uint32_t report_id = 0;
    uint32_t usage_min = 0;
    uint32_t usage_max = 0;

    uint32_t input_bits = 0;
    int modifier_found = 0;
    int keys_found = 0;

    uint16_t offset = 0;
    while (offset < length) {
        uint8_t prefix = desc[offset++];
        uint8_t item_size = (uint8_t)(prefix & 0x3u);
        uint8_t item_type = (uint8_t)((prefix >> 2) & 0x3u);
        uint8_t item_tag = (uint8_t)(prefix >> 4);
        if (item_size == 3) item_size = 4;
        if ((uint16_t)(offset + item_size) > length) break;

        uint32_t value = 0;
        for (uint8_t i = 0; i < item_size; i++) {
            value |= (uint32_t)desc[offset + i] << (8u * i);
        }
        offset = (uint16_t)(offset + item_size);

        if (item_type == HID_ITEM_TYPE_GLOBAL) {
            switch (item_tag) {
                case HID_GLOBAL_USAGE_PAGE: usage_page = value; break;
                case HID_GLOBAL_REPORT_SIZE: report_size = value; break;
                case HID_GLOBAL_REPORT_ID:
                    if (input_bits != 0) return -1;  /* one input report */
                    report_id = value & 0xFFu;
                    break;
                case HID_GLOBAL_REPORT_COUNT: report_count = value; break;
                default: break;
            }
        } else if (item_type == HID_ITEM_TYPE_LOCAL) {
            switch (item_tag) {
                case HID_LOCAL_USAGE: usage_min = usage_max = value & 0xFFFFu; break;
                case HID_LOCAL_USAGE_MIN: usage_min = value & 0xFFFFu; break;
                case HID_LOCAL_USAGE_MAX: usage_max = value & 0xFFFFu; break;
                default: break;
            }
        } else if (item_type == HID_ITEM_TYPE_MAIN) {
            if (item_tag == HID_MAIN_INPUT) {
                uint32_t bits = report_size * report_count;
                uint32_t prefix_bytes = report_id ? 1u : 0u;
                int variable = (value & 0x2u) != 0;
                int array = (value & 0x1u) == 0;

                if (usage_page == HID_USAGE_PAGE_KEYBOARD &&
                    report_size == 1 && report_count == 8 && variable &&
                    usage_min == 0xE0 && usage_max == 0xE7 &&
                    !modifier_found) {
                    out->modifier_offset =
                        (uint8_t)(prefix_bytes + input_bits / 8u);
                    modifier_found = 1;
                } else if (usage_page == HID_USAGE_PAGE_KEYBOARD &&
                           report_size == 8 && report_count >= 6 && array &&
                           !keys_found) {
                    out->key_offset =
                        (uint8_t)(prefix_bytes + input_bits / 8u);
                    out->key_count = (uint8_t)(report_count > 8 ? 8 : report_count);
                    keys_found = 1;
                }

                input_bits += bits;
            }
        }

        if (item_type == HID_ITEM_TYPE_MAIN && item_tag == HID_MAIN_END) {
            /* The keyboard collection is complete. */
            if (modifier_found && keys_found) break;
        }
    }

    if (!modifier_found || !keys_found) return -1;

    out->report_id = (uint8_t)report_id;
    out->data_offset = report_id ? 1 : 0;
    out->report_length =
        (uint8_t)(out->data_offset + (input_bits + 7u) / 8u);
    if (out->report_length == 0 || out->report_length > 64) return -1;
    if ((uint32_t)out->modifier_offset >= out->report_length) return -1;
    if ((uint32_t)out->key_offset + out->key_count > out->report_length) return -1;
    if (out->modifier_offset == out->key_offset) return -1;
    return 0;
}

void usbhid_handle_report(const usbhid_report_layout_t* layout,
                          const uint8_t* report, uint16_t length) {
    if (!layout || !report || length < layout->report_length) return;
    if (layout->report_id != 0 && report[0] != layout->report_id) return;

    hid_inject_keys(&report[layout->modifier_offset],
                    &report[layout->key_offset], layout->key_count);
}

void usbhid_handle_boot_report(const uint8_t* report, uint16_t length) {
    if (!report || length < USBHID_BOOT_REPORT_SIZE) return;

    hid_inject_keys(&report[0], &report[2], 6);
}
