#include <drivers/keymap.h>

/* Layout tables.
 *
 * PS/2 tables are indexed by scan code set 1 (0x00-0x7F, release bit already
 * cleared). HID tables are indexed by usage ID on usage page 0x07; the usage
 * identifies a physical position, so the French table is a permuted copy of
 * the US one for the letter rows.
 *
 * Entries that stay 0 are either not present on that layout or have no ASCII
 * representation in the console font.
 */

static const char ps2_us_plain[128] = {
    [0x01] = 0x1B, [0x02] = '1', [0x03] = '2', [0x04] = '3',
    [0x05] = '4',  [0x06] = '5', [0x07] = '6', [0x08] = '7',
    [0x09] = '8',  [0x0A] = '9', [0x0B] = '0', [0x0C] = '-',
    [0x0D] = '=',  [0x0E] = '\b', [0x0F] = '\t',
    [0x10] = 'q', [0x11] = 'w', [0x12] = 'e', [0x13] = 'r',
    [0x14] = 't', [0x15] = 'y', [0x16] = 'u', [0x17] = 'i',
    [0x18] = 'o', [0x19] = 'p', [0x1A] = '[', [0x1B] = ']',
    [0x1C] = '\n',
    [0x1E] = 'a', [0x1F] = 's', [0x20] = 'd', [0x21] = 'f',
    [0x22] = 'g', [0x23] = 'h', [0x24] = 'j', [0x25] = 'k',
    [0x26] = 'l', [0x27] = ';', [0x28] = '\'', [0x29] = '`',
    [0x2B] = '\\',
    [0x2C] = 'z', [0x2D] = 'x', [0x2E] = 'c', [0x2F] = 'v',
    [0x30] = 'b', [0x31] = 'n', [0x32] = 'm', [0x33] = ',',
    [0x34] = '.', [0x35] = '/', [0x37] = '*', [0x39] = ' ',
    [0x47] = '7', [0x48] = '8', [0x49] = '9', [0x4A] = '-',
    [0x4B] = '4', [0x4C] = '5', [0x4D] = '6', [0x4E] = '+',
    [0x4F] = '1', [0x50] = '2', [0x51] = '3', [0x52] = '0',
    [0x53] = '.', [0x56] = '\\',
};

static const char ps2_us_shift[128] = {
    [0x01] = 0x1B, [0x02] = '!', [0x03] = '@', [0x04] = '#',
    [0x05] = '$',  [0x06] = '%', [0x07] = '^', [0x08] = '&',
    [0x09] = '*',  [0x0A] = '(', [0x0B] = ')', [0x0C] = '_',
    [0x0D] = '+',  [0x0E] = '\b', [0x0F] = '\t',
    [0x10] = 'Q', [0x11] = 'W', [0x12] = 'E', [0x13] = 'R',
    [0x14] = 'T', [0x15] = 'Y', [0x16] = 'U', [0x17] = 'I',
    [0x18] = 'O', [0x19] = 'P', [0x1A] = '{', [0x1B] = '}',
    [0x1C] = '\n',
    [0x1E] = 'A', [0x1F] = 'S', [0x20] = 'D', [0x21] = 'F',
    [0x22] = 'G', [0x23] = 'H', [0x24] = 'J', [0x25] = 'K',
    [0x26] = 'L', [0x27] = ':', [0x28] = '"', [0x29] = '~',
    [0x2B] = '|',
    [0x2C] = 'Z', [0x2D] = 'X', [0x2E] = 'C', [0x2F] = 'V',
    [0x30] = 'B', [0x31] = 'N', [0x32] = 'M', [0x33] = '<',
    [0x34] = '>', [0x35] = '?', [0x37] = '*', [0x39] = ' ',
    [0x47] = '7', [0x48] = '8', [0x49] = '9', [0x4A] = '-',
    [0x4B] = '4', [0x4C] = '5', [0x4D] = '6', [0x4E] = '+',
    [0x4F] = '1', [0x50] = '2', [0x51] = '3', [0x52] = '0',
    [0x53] = '.', [0x56] = '|',
};

/* French AZERTY (PC/ISO). Accented keys fall back to their base letter. */
static const char ps2_fr_plain[128] = {
    [0x01] = 0x1B, [0x02] = '&', [0x03] = 'e', [0x04] = '"',
    [0x05] = '\'', [0x06] = '(', [0x07] = '-', [0x08] = 'e',
    [0x09] = '_',  [0x0A] = 'c', [0x0B] = 'a', [0x0C] = ')',
    [0x0D] = '=',  [0x0E] = '\b', [0x0F] = '\t',
    [0x10] = 'a', [0x11] = 'z', [0x12] = 'e', [0x13] = 'r',
    [0x14] = 't', [0x15] = 'y', [0x16] = 'u', [0x17] = 'i',
    [0x18] = 'o', [0x19] = 'p', [0x1A] = '^', [0x1B] = '$',
    [0x1C] = '\n',
    [0x1E] = 'q', [0x1F] = 's', [0x20] = 'd', [0x21] = 'f',
    [0x22] = 'g', [0x23] = 'h', [0x24] = 'j', [0x25] = 'k',
    [0x26] = 'l', [0x27] = 'm', [0x28] = 'u', [0x29] = 0,
    [0x2B] = '*',
    [0x2C] = 'w', [0x2D] = 'x', [0x2E] = 'c', [0x2F] = 'v',
    [0x30] = 'b', [0x31] = 'n', [0x32] = ',', [0x33] = ';',
    [0x34] = ':', [0x35] = '!', [0x37] = '*', [0x39] = ' ',
    [0x47] = '7', [0x48] = '8', [0x49] = '9', [0x4A] = '-',
    [0x4B] = '4', [0x4C] = '5', [0x4D] = '6', [0x4E] = '+',
    [0x4F] = '1', [0x50] = '2', [0x51] = '3', [0x52] = '0',
    [0x53] = '.', [0x56] = '<',
};

static const char ps2_fr_shift[128] = {
    [0x01] = 0x1B, [0x02] = '1', [0x03] = '2', [0x04] = '3',
    [0x05] = '4',  [0x06] = '5', [0x07] = '6', [0x08] = '7',
    [0x09] = '8',  [0x0A] = '9', [0x0B] = '0', [0x0C] = 0,
    [0x0D] = '+',  [0x0E] = '\b', [0x0F] = '\t',
    [0x10] = 'A', [0x11] = 'Z', [0x12] = 'E', [0x13] = 'R',
    [0x14] = 'T', [0x15] = 'Y', [0x16] = 'U', [0x17] = 'I',
    [0x18] = 'O', [0x19] = 'P', [0x1A] = 0, [0x1B] = '#',
    [0x1C] = '\n',
    [0x1E] = 'Q', [0x1F] = 'S', [0x20] = 'D', [0x21] = 'F',
    [0x22] = 'G', [0x23] = 'H', [0x24] = 'J', [0x25] = 'K',
    [0x26] = 'L', [0x27] = 'M', [0x28] = '%', [0x29] = 0,
    [0x2B] = 0,
    [0x2C] = 'W', [0x2D] = 'X', [0x2E] = 'C', [0x2F] = 'V',
    [0x30] = 'B', [0x31] = 'N', [0x32] = '?', [0x33] = '.',
    [0x34] = '/', [0x35] = 0, [0x37] = '*', [0x39] = ' ',
    [0x47] = '7', [0x48] = '8', [0x49] = '9', [0x4A] = '-',
    [0x4B] = '4', [0x4C] = '5', [0x4D] = '6', [0x4E] = '+',
    [0x4F] = '1', [0x50] = '2', [0x51] = '3', [0x52] = '0',
    [0x53] = '.', [0x56] = '>',
};

/* AltGr layer. Only the French number row defines printable ASCII. */
static const char ps2_fr_altgr[128] = {
    [0x03] = '~', [0x04] = '#', [0x05] = '{', [0x06] = '[',
    [0x07] = '|', [0x08] = '`', [0x09] = '\\', [0x0A] = '^',
    [0x0B] = '@',
};

/* USB HID usage IDs on usage page 0x07. */
static const char hid_us_plain[128] = {
    [0x04] = 'a', [0x05] = 'b', [0x06] = 'c', [0x07] = 'd',
    [0x08] = 'e', [0x09] = 'f', [0x0A] = 'g', [0x0B] = 'h',
    [0x0C] = 'i', [0x0D] = 'j', [0x0E] = 'k', [0x0F] = 'l',
    [0x10] = 'm', [0x11] = 'n', [0x12] = 'o', [0x13] = 'p',
    [0x14] = 'q', [0x15] = 'r', [0x16] = 's', [0x17] = 't',
    [0x18] = 'u', [0x19] = 'v', [0x1A] = 'w', [0x1B] = 'x',
    [0x1C] = 'y', [0x1D] = 'z',
    [0x1E] = '1', [0x1F] = '2', [0x20] = '3', [0x21] = '4',
    [0x22] = '5', [0x23] = '6', [0x24] = '7', [0x25] = '8',
    [0x26] = '9', [0x27] = '0',
    [0x28] = '\n', [0x29] = 0x1B, [0x2A] = '\b', [0x2B] = '\t',
    [0x2C] = ' ', [0x2D] = '-', [0x2E] = '=', [0x2F] = '[',
    [0x30] = ']', [0x31] = '\\', [0x32] = '#', [0x33] = ';',
    [0x34] = '\'', [0x35] = '`', [0x36] = ',', [0x37] = '.',
    [0x38] = '/',
};

static const char hid_us_shift[128] = {
    [0x04] = 'A', [0x05] = 'B', [0x06] = 'C', [0x07] = 'D',
    [0x08] = 'E', [0x09] = 'F', [0x0A] = 'G', [0x0B] = 'H',
    [0x0C] = 'I', [0x0D] = 'J', [0x0E] = 'K', [0x0F] = 'L',
    [0x10] = 'M', [0x11] = 'N', [0x12] = 'O', [0x13] = 'P',
    [0x14] = 'Q', [0x15] = 'R', [0x16] = 'S', [0x17] = 'T',
    [0x18] = 'U', [0x19] = 'V', [0x1A] = 'W', [0x1B] = 'X',
    [0x1C] = 'Y', [0x1D] = 'Z',
    [0x1E] = '!', [0x1F] = '@', [0x20] = '#', [0x21] = '$',
    [0x22] = '%', [0x23] = '^', [0x24] = '&', [0x25] = '*',
    [0x26] = '(', [0x27] = ')',
    [0x28] = '\n', [0x29] = 0x1B, [0x2A] = '\b', [0x2B] = '\t',
    [0x2C] = ' ', [0x2D] = '_', [0x2E] = '+', [0x2F] = '{',
    [0x30] = '}', [0x31] = '|', [0x32] = '~', [0x33] = ':',
    [0x34] = '"', [0x35] = '~', [0x36] = '<', [0x37] = '>',
    [0x38] = '?',
};

/* French AZERTY by physical position (HID usages are positions). */
static const char hid_fr_plain[128] = {
    [0x04] = 'q', [0x05] = 'b', [0x06] = 'c', [0x07] = 'd',
    [0x08] = 'e', [0x09] = 'f', [0x0A] = 'g', [0x0B] = 'h',
    [0x0C] = 'i', [0x0D] = 'j', [0x0E] = 'k', [0x0F] = 'l',
    [0x10] = ',', [0x11] = 'n', [0x12] = 'o', [0x13] = 'p',
    [0x14] = 'a', [0x15] = 'r', [0x16] = 's', [0x17] = 't',
    [0x18] = 'u', [0x19] = 'v', [0x1A] = 'z', [0x1B] = 'x',
    [0x1C] = 'y', [0x1D] = 'w',
    [0x1E] = '&', [0x1F] = 'e', [0x20] = '"', [0x21] = '\'',
    [0x22] = '(', [0x23] = '-', [0x24] = 'e', [0x25] = '_',
    [0x26] = 'c', [0x27] = 'a',
    [0x28] = '\n', [0x29] = 0x1B, [0x2A] = '\b', [0x2B] = '\t',
    [0x2C] = ' ', [0x2D] = ')', [0x2E] = '=', [0x2F] = '^',
    [0x30] = '$', [0x32] = '*', [0x33] = 'm', [0x34] = 'u',
    [0x35] = 0, [0x36] = ';', [0x37] = ':', [0x38] = '!',
    [0x64] = '<',
};

static const char hid_fr_shift[128] = {
    [0x04] = 'Q', [0x05] = 'B', [0x06] = 'C', [0x07] = 'D',
    [0x08] = 'E', [0x09] = 'F', [0x0A] = 'G', [0x0B] = 'H',
    [0x0C] = 'I', [0x0D] = 'J', [0x0E] = 'K', [0x0F] = 'L',
    [0x10] = '?', [0x11] = 'N', [0x12] = 'O', [0x13] = 'P',
    [0x14] = 'A', [0x15] = 'R', [0x16] = 'S', [0x17] = 'T',
    [0x18] = 'U', [0x19] = 'V', [0x1A] = 'Z', [0x1B] = 'X',
    [0x1C] = 'Y', [0x1D] = 'W',
    [0x1E] = '1', [0x1F] = '2', [0x20] = '3', [0x21] = '4',
    [0x22] = '5', [0x23] = '6', [0x24] = '7', [0x25] = '8',
    [0x26] = '9', [0x27] = '0',
    [0x28] = '\n', [0x29] = 0x1B, [0x2A] = '\b', [0x2B] = '\t',
    [0x2C] = ' ', [0x2D] = 0, [0x2E] = '+', [0x2F] = 0,
    [0x30] = '#', [0x32] = 0, [0x33] = 'M', [0x34] = '%',
    [0x35] = 0, [0x36] = '.', [0x37] = '/', [0x38] = 0,
    [0x64] = '>',
};

static const char hid_fr_altgr[128] = {
    [0x1F] = '~', [0x20] = '#', [0x21] = '{', [0x22] = '[',
    [0x23] = '|', [0x24] = '`', [0x25] = '\\', [0x26] = '^',
    [0x27] = '@',
};

static keymap_id_t current_layout = KEYMAP_US;

static int ascii_lower(char c) {
    if (c >= 'A' && c <= 'Z') return (int)(c - 'A' + 'a');
    return (int)c;
}

static int name_equals(const char* a, const char* b) {
    while (*a && *b) {
        if (ascii_lower(*a) != ascii_lower(*b)) return 0;
        a++;
        b++;
    }
    return *a == 0 && *b == 0;
}

void keymap_init(void) {
    current_layout = KEYMAP_US;
}

keymap_id_t keymap_current(void) {
    return current_layout;
}

const char* keymap_name(keymap_id_t id) {
    switch (id) {
        case KEYMAP_FR: return "fr";
        case KEYMAP_US:
        default:        return "us";
    }
}

const char* keymap_label(keymap_id_t id) {
    switch (id) {
        case KEYMAP_FR: return "fr (AZERTY)";
        case KEYMAP_US:
        default:        return "us (QWERTY)";
    }
}

int keymap_set_by_name(const char* name) {
    if (!name || !name[0]) return -1;
    if (name_equals(name, "us") || name_equals(name, "qwerty") ||
        name_equals(name, "en")) {
        current_layout = KEYMAP_US;
        return 0;
    }
    if (name_equals(name, "fr") || name_equals(name, "azerty") ||
        name_equals(name, "french")) {
        current_layout = KEYMAP_FR;
        return 0;
    }
    return -1;
}

char keymap_ps2_char(uint8_t scancode, int shift, int altgr) {
    if (scancode >= 128) return 0;
    if (current_layout == KEYMAP_FR) {
        if (altgr && ps2_fr_altgr[scancode]) return ps2_fr_altgr[scancode];
        return shift ? ps2_fr_shift[scancode] : ps2_fr_plain[scancode];
    }
    return shift ? ps2_us_shift[scancode] : ps2_us_plain[scancode];
}

char keymap_hid_char(uint8_t usage, int shift, int altgr) {
    if (usage >= 128) return 0;
    if (current_layout == KEYMAP_FR) {
        if (altgr && hid_fr_altgr[usage]) return hid_fr_altgr[usage];
        return shift ? hid_fr_shift[usage] : hid_fr_plain[usage];
    }
    return shift ? hid_us_shift[usage] : hid_us_plain[usage];
}
