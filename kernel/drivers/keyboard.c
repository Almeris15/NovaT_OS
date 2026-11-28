#include <stdint.h>
#include <drivers/keyboard.h>
#include <drivers/console.h>
#include <drivers/serial.h>
#include <fs/devfs.h>

/* Keyboard state */
static char key_buffer[256];
static uint8_t buffer_head = 0;
static uint8_t buffer_tail = 0;
static uint8_t buffer_count = 0;

/* Keyboard scancode to ASCII lookup table */
static const char scancode_table[128] = {
    0,   0x1B, '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', '-', '=', '\b', '\t',
    'q', 'w', 'e', 'r', 't', 'y', 'u', 'i', 'o', 'p', '[', ']', '\n', 0, 'a', 's',
    'd', 'f', 'g', 'h', 'j', 'k', 'l', ';', '\'', '`', 0, '\\', 'z', 'x', 'c', 'v',
    'b', 'n', 'm', ',', '.', '/', 0, '*', 0, ' ', 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, '7', '8', '9', '-', '4', '5', '6', '+', '1',
    '2', '3', '0', '.', 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0
};

/* Keyboard state flags */
static uint8_t shift_pressed = 0;
static uint8_t ctrl_pressed = 0;
static uint8_t alt_pressed = 0;

/* Secondary input source (USB HID) refills the ring when the shell polls. */
static keyboard_poll_fn_t poll_hook = 0;

/* I/O helpers */
static inline uint8_t inb(uint16_t port) {
    uint8_t value;
    __asm__ __volatile__("inb %1, %0" : "=a" (value) : "Nd" (port));
    return value;
}

static inline uint64_t irq_save(void) {
    uint64_t flags;
    __asm__ __volatile__("pushfq; popq %0; cli" : "=r" (flags) :: "memory");
    return flags;
}

static inline void irq_restore(uint64_t flags) {
    __asm__ __volatile__("pushq %0; popfq" :: "r" (flags) : "memory", "cc");
}

/* Keyboard IRQ handler (IRQ1) */
uint64_t keyboard_handler(void* frame_ptr) {
    (void)frame_ptr; /* Unused for now */

    uint8_t scancode = inb(0x60);
    uint8_t released = scancode & 0x80;
    scancode &= 0x7F;

    /* Feed entropy from keyboard events */
    devfs_collect_keyboard_entropy(scancode);

    /* Handle modifier keys */
    if (scancode == 0x2A || scancode == 0x36) {  /* Shift */
        shift_pressed = !released;
        return 0;
    }
    if (scancode == 0x1D) {  /* Ctrl */
        ctrl_pressed = !released;
        return 0;
    }
    if (scancode == 0x38) {  /* Alt */
        alt_pressed = !released;
        return 0;
    }

    if (!released && scancode < 128) {
        char ch = scancode_table[scancode];

        if (ch) {
            /* Convert to uppercase if shift pressed */
            if (shift_pressed && ch >= 'a' && ch <= 'z') {
                ch = ch - 'a' + 'A';
            }

            /* Diagnostic used by the keyboard release test: every key press
             * that produces a character is visible on the serial log. */
            if (ch >= 32 && ch < 127) {
                serial_printf("[kbd] scancode=%02x ascii='%c'\n", scancode, ch);
            } else {
                serial_printf("[kbd] scancode=%02x\n", scancode);
            }

            /* Add to buffer */
            if (buffer_count < 255) {
                key_buffer[buffer_tail] = ch;
                buffer_tail = (buffer_tail + 1) % 256;
                buffer_count++;
            }
        }
    }

    return 0; /* Do not request stack switch */
}

/* Initialize keyboard driver */
void keyboard_init(void) {
    buffer_head = 0;
    buffer_tail = 0;
    buffer_count = 0;
    shift_pressed = 0;
    ctrl_pressed = 0;
    alt_pressed = 0;
}

/* Check if key available. Polling the secondary source here means a shell that
 * spins on keyboard_getchar_nb() accepts USB HID reports without an extra
 * kernel task or IRQ path. */
uint8_t keyboard_available(void) {
    if (poll_hook) poll_hook();
    return buffer_count > 0;
}

void keyboard_set_poll_hook(keyboard_poll_fn_t hook) {
    poll_hook = hook;
}

void keyboard_inject_char(char ch) {
    if (ch == 0) return;

    uint64_t flags = irq_save();
    if (buffer_count < 255) {
        key_buffer[buffer_tail] = ch;
        buffer_tail = (buffer_tail + 1) % 256;
        buffer_count++;
    }
    irq_restore(flags);
}

/* Get next key (blocking) */
char keyboard_getchar(void) {
    /* Ensure interrupts are enabled while waiting */
    __asm__ __volatile__("sti");
    
    while (!keyboard_available()) {
        __asm__ __volatile__("hlt");
    }
    
    char ch = key_buffer[buffer_head];
    buffer_head = (buffer_head + 1) % 256;
    buffer_count--;
    
    return ch;
}

/* Get next key (non-blocking) */
char keyboard_getchar_nb(void) {
    if (!keyboard_available()) {
        return 0;
    }
    
    char ch = key_buffer[buffer_head];
    buffer_head = (buffer_head + 1) % 256;
    buffer_count--;
    
    return ch;
}
