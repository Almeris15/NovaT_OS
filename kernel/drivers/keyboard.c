#include <stdint.h>
#include <drivers/keyboard.h>
#include <drivers/keymap.h>
#include <drivers/console.h>
#include <drivers/serial.h>
#include <fs/devfs.h>

/* Keyboard state */
static char key_buffer[256];
static volatile uint8_t buffer_head = 0;
static volatile uint8_t buffer_tail = 0;
static volatile uint8_t buffer_count = 0;

/* Keyboard state flags */
static uint8_t shift_pressed = 0;
static uint8_t ctrl_pressed = 0;
static uint8_t alt_pressed = 0;
static uint8_t altgr_pressed = 0;
static uint8_t extended_prefix = 0;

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

    uint8_t raw = inb(0x60);

    /* Scan code set 1 marks extended keys with a 0xE0 prefix (arrows, right
     * Ctrl, right Alt, keypad Enter). The prefix is a byte of its own; consume
     * it so the following key is not decoded as a main-block character. */
    if (raw == 0xE0) {
        extended_prefix = 1;
        return 0;
    }

    uint8_t released = raw & 0x80;
    uint8_t scancode = raw & 0x7F;

    /* Feed entropy from keyboard events */
    devfs_collect_keyboard_entropy(scancode);

    if (extended_prefix) {
        extended_prefix = 0;
        if (scancode == 0x38) {       /* right Alt is AltGr */
            altgr_pressed = !released;
        } else if (scancode == 0x1D) { /* right Ctrl */
            ctrl_pressed = !released;
        } else if (!released && (scancode == 0x48 || scancode == 0x50)) {
            /* Reserve non-ASCII values for the shell's line editor. */
            char key = scancode == 0x48 ? (char)0x80 : (char)0x81;
            if (buffer_count < 255) {
                key_buffer[buffer_tail] = key;
                buffer_tail = (buffer_tail + 1) % 256;
                buffer_count++;
            }
        }
        return 0;
    }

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

    if (!released) {
        char ch = keymap_ps2_char(scancode, shift_pressed, altgr_pressed);

        if (ch) {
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
    altgr_pressed = 0;
    extended_prefix = 0;
    keymap_init();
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

/* Get next key (blocking). A ring-3 syscall cannot yield from inside the
 * kernel and resume here because the syscall ABI only preserves the user
 * frame, so wait for the keyboard IRQ with interrupts enabled. Timer ticks
 * during the wait are ignored by the priority guard for the running task;
 * the shell's polling path uses sys_yield() from kernel mode when it wants
 * lower-priority tasks to run. */
char keyboard_getchar(void) {
    /* Ensure interrupts are enabled while waiting */
    __asm__ __volatile__("sti");

    while (!keyboard_available()) {
        __asm__ __volatile__("hlt");
    }

    return keyboard_getchar_nb();
}

/* Get next key (non-blocking) */
char keyboard_getchar_nb(void) {
    if (!keyboard_available()) {
        return 0;
    }

    uint64_t flags = irq_save();
    if (buffer_count == 0) {
        irq_restore(flags);
        return 0;
    }
    char ch = key_buffer[buffer_head];
    buffer_head = (buffer_head + 1) % 256;
    buffer_count--;
    irq_restore(flags);

    return ch;
}
