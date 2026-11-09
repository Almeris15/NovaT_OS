#include <stddef.h>
#include <stdint.h>
#include <stddef.h>
#include <stdint.h>
#include <drivers/console.h>
#include <drivers/framebuffer.h>
#include <debug.h>
#include <mm/paging.h>
#include <drivers/timer.h>
#include <mm/heap.h>
#include <drivers/keyboard.h>
#include <task/task.h>
#include <arch/x86_64/gdt.h>
#include <arch/x86_64/idt.h>
#include <drivers/serial.h>
#include <arch/x86_64/pic.h>
#include <panic.h>
#include <arch/x86_64/syscall.h>
#include <mm/vmm.h>
#include <drivers/ata.h>
#include <fs/btrfs.h>
#include "boot_contract.h"
#include "shell.h"
#include <task/signal.h>
#include <fs/devfs.h>
#include "shell.h"
#include <task/signal.h>
#include <fs/devfs.h>
#include <mm/cow.h>

/* Debug flag: set to 1 from GDB to allow the kernel to continue past the
 * pre-`sti` spin loop. Kept in .data by being a file-scope variable.
 * For automated runs we default this to 1 so the VM continues past the
 * pre-STI debug spin without requiring a debugger. */
volatile int __debug_sti_continue = 1;

/* Set to 0 from GDB to pause after the VGA dump for boot debugging. */
volatile int __gdb_pause_after_vga = 1;

/* Set to 1 from GDB to stop after the front page during boot debugging. */
volatile int __halt_after_frontpage = 0;

// Hybrid kernel scaffold: thin microkernel-like core with in-kernel services.
// 64-bit long mode: GDT + IDT + Paging (done in bootloader)
// Phase 3: Multitasking (scheduler) + IPC stubs.

static void idle_task(void) {
    for (;;) {
        __asm__ __volatile__("hlt");
    }
}

static void blinker_task(void) {
    for (;;) {
        console_set_color(VGA_LIGHTGREEN, VGA_BLACK);
        console_write("[Task A] tick\n");
        timer_sleep_ms(500);
    }
}

static void writer_task(void) {
    for (;;) {
        console_set_color(VGA_LIGHTCYAN, VGA_BLACK);
        console_write("[Task B] pong\n");
        timer_sleep_ms(700);
    }
}

static void counter_task(void) {
    int count = 0;
    for (;;) {
        console_set_color(VGA_LIGHTMAG, VGA_BLACK);
        console_printf("[Task C] count=%d\n", count++);
        timer_sleep_ms(1000);
    }
}

/* Raw COM1 writer task used for debugging scheduler and serial delivery.
 * This task runs in kernel mode and emits a single character repeatedly
 * directly to the serial port using outb so we can observe scheduler-run
 * behavior even if higher-level serial helpers are impacted. */
static void raw_com1_task(void) {
    for (;;) {
        __asm__ __volatile__("mov $0x3F8, %%dx; mov $'X', %%al; out %%al, %%dx" ::: "dx", "al");
        /* Small busy-wait to throttle output */
        for (volatile int i = 0; i < 200000; ++i) { __asm__ __volatile__("pause"); }
    }
}

static void debug_task(void) {
    for (;;) {
        /* Emit a frequent heartbeat to help verify scheduler and IRQs. */
        serial_printf("[debug] System running, tasks=%d\n", 4);
        /* Also emit a COM1 breadcrumb for minimal confirmation */
        __asm__ __volatile__("mov $0x3F8, %%dx; mov $'D', %%al; out %%al, %%dx" ::: "dx", "al");
        /* Busy-wait small loop instead of sleeping to avoid relying on timer IRQs */
        for (volatile int i = 0; i < 1000000; ++i) { __asm__ __volatile__("pause"); }
    }
}

/* Display a clean front page for the OS */
void display_front_page(void) {
    /* Skip console_clear to avoid potential issues during early boot */
    console_set_color(VGA_LIGHTCYAN, VGA_BLACK);
    
    /* Title */
    console_write("\n\n");
    console_write("╔════════════════════════════════════════════════════════════════╗\n");
    console_write("║                  NovaT Operating System v0.1                   ║\n");
    console_write("║                   64-bit Microkernel Edition                   ║\n");
    console_write("╚════════════════════════════════════════════════════════════════╝\n");
    
    console_set_color(VGA_LIGHTGREEN, VGA_BLACK);
    console_write("\n[+] System Information\n");
    console_set_color(VGA_WHITE, VGA_BLACK);
    console_write("\n");
}

/* Raw COM1 helpers: single-byte outb emissions to ensure diagnostics
 * survive when higher-level serial helpers or buffering are unreliable.
 */
static inline void raw_com1_putc(char c) {
    __asm__ __volatile__("mov %0, %%al; mov $0x3F8, %%dx; out %%al, %%dx" :: "r"((unsigned char)c) : "al", "dx");
}

static void raw_com1_puts(const char *s) {
    while (*s) {
        raw_com1_putc(*s++);
    }
}

static void raw_com1_hex64(unsigned long v) {
    const char *hex = "0123456789ABCDEF";
    char buf[19];
    buf[0] = '0'; buf[1] = 'x';
    for (int i = 0; i < 16; ++i) {
        buf[17 - i] = hex[v & 0xF];
        v >>= 4;
    }
    buf[18] = '\0';
    raw_com1_puts(buf);
}

/* Format a 64-bit value into a 0x-prefixed, zero-padded 16-digit hex string.
 * Buffer must be at least 19 bytes.
 */
static void format_hex64(unsigned long v, char *buf, size_t bufsz) {
    const char *hex = "0123456789ABCDEF";
    if (!buf || bufsz < 19) return;
    buf[0] = '0'; buf[1] = 'x';
    for (int i = 0; i < 16; ++i) {
        buf[17 - i] = hex[v & 0xF];
        v >>= 4;
    }
    buf[18] = '\0';
}

/* Extern symbols from assembly for kernel and IST stacks so we can validate
 * frame-pointer addresses before dereferencing them. These labels are
 * defined in `kernel_entry.asm`.
 */
extern char kernel_stack[];
extern char kernel_stack_top[];
extern char ist1_stack[];
extern char ist1_stack_top[];

/* Dump the VGA text buffer to the serial port so VGA-only output is
 * captured in serial logs. This is a best-effort, simple implementation
 * intended for early-boot diagnostics. */
static void dump_vga_to_serial(void) {
    volatile uint16_t *vga = (uint16_t *)0xB8000;
    for (int row = 0; row < 25; ++row) {
        char line[82];
        int idx = 0;
        for (int col = 0; col < 80; ++col) {
            uint16_t cell = vga[row * 80 + col];
            char ch = (char)(cell & 0xFF);
            if (ch < 32) ch = ' ';
            line[idx++] = ch;
        }
        line[idx++] = '\r';
        line[idx] = '\0';
        serial_puts(line);
        serial_puts("\n");
    }
}


/* Forward declaration for the bootstrap that creates tasks and starts scheduler */
void btrfs_placeholder(void);
void scheduler_bootstrap(void);

/* C entry point after early ASM init */
void kmain_init(const boot_params_t* boot_params) {
    static int entered = 0;
    if (entered) {
        for (;;) {
            __asm__ __volatile__("cli; hlt");
        }
    }
    entered = 1;

    serial_init();
    console_init();
    console_set_color(VGA_WHITE, VGA_BLACK);
    serial_puts("kmain_init: start\r\n");
    /* Emit early CR3 (page-table base) to both serial and raw COM1 so
     * early boot page-table state is recorded even if later subsystems fail. */
    {
        uint64_t early_cr3 = 0;
        __asm__ __volatile__("mov %%cr3, %0" : "=r"(early_cr3));
        char _hexbuf[19];
        format_hex64(early_cr3, _hexbuf, sizeof(_hexbuf));
        serial_puts("BOOT-CR3=");
        serial_puts(_hexbuf);
        serial_puts("\r\n");
        /* Raw COM1 fallback */
        raw_com1_puts("\n===BOOT_CR3===\n");
        raw_com1_hex64(early_cr3);
        raw_com1_puts("\n===BOOT_CR3_END===\n");
    }
    /* Very-low-level breadcrumb: mark just before enabling runtime debug
     * (useful if higher-level serial logging crashes). */
    __asm__ __volatile__("mov $0x3F8, %%dx; mov $'1', %%al; out %%al, %%dx" ::: "dx", "al");
    /* Enable verbose runtime debug output so heartbeat and scheduler
     * breadcrumbs are emitted during early testing runs. Remove or
     * lower this in production. */
    debug_set_level(LOG_DEBUG);
    /* Breadcrumb after enabling runtime debug */
    __asm__ __volatile__("mov $0x3F8, %%dx; mov $'2', %%al; out %%al, %%dx" ::: "dx", "al");

    /* Mask ALL PIC IRQs first to prevent spurious interrupts */
    __asm__ __volatile__(
        "mov $0xFF, %%al; out %%al, $0x21;"  /* Mask all master PIC */
        "out %%al, $0xA1"                     /* Mask all slave PIC */
        : : : "al"
    );

    /* Initialize paging/frame allocator and VMM, and map the kernel heap region
     * so the heap (malloc) can be used by task creation and other subsystems.
     */
    if (!paging_init_allocator(boot_params)) {
        serial_puts("[boot] Kernel rejected unsafe boot parameters; halting\n");
        for (;;) {
            __asm__ __volatile__("cli; hlt");
        }
    }
    debug_phase("before_vmm_init");
    serial_puts("[init] before vmm_init\r\n");
    /* Dump CR3 and the computed kernel virtual PML4 pointer to validate
     * that the kernel's KERNEL_BASE assumption matches the loader's mapping.
     */
    {
        uint64_t cr3 = 0;
        __asm__ __volatile__("mov %%cr3, %0" : "=r" (cr3));
        /* Use a small local helper to print 64-bit hex values since the
         * kernel's printf implementation has limited format support.
         */
        {
            char buf[20];
            const char *hex = "0123456789ABCDEF";
            uint64_t v = cr3;
            buf[0] = '0'; buf[1] = 'x';
            for (int i = 0; i < 16; ++i) {
                buf[17 - i] = hex[v & 0xF];
                v >>= 4;
            }
            buf[18] = '\r';
            buf[19] = '\0';
            serial_puts("[init] CR3=");
            serial_puts(buf);
            serial_puts("\n");
        }
        uint64_t *pml4 = (uint64_t*)(cr3 + KERNEL_BASE);
        {
            char buf[20];
            const char *hex = "0123456789ABCDEF";
            uint64_t v = (uint64_t)pml4;
            buf[0] = '0'; buf[1] = 'x';
            for (int i = 0; i < 16; ++i) {
                buf[17 - i] = hex[v & 0xF];
                v >>= 4;
            }
            buf[18] = '\r';
            buf[19] = '\0';
            serial_puts("[init] pml4 virt=");
            serial_puts(buf);
            serial_puts("\n");
        }
    }
    vmm_init();
    /* Breadcrumb after vmm_init */
    __asm__ __volatile__("mov $0x3F8, %%dx; mov $'4', %%al; out %%al, %%dx" ::: "dx", "al");
    debug_phase("after_vmm_init");
    serial_puts("[init] after vmm_init\r\n");
    /* Emit a raw COM1 marker before loading the IDT to ensure the
     * operation is reached and observable even if higher-level logging
     * is unreliable. Then load the IDT and emit another marker. */
    /* Ensure PIC is masked before we touch IDT to avoid spurious IRQs
     * arriving before the CPU has a valid IDTR. Some boot environments
     * may leave PIC or PIT active; explicitly mask both PICs here. */
    pic_set_masks(0xFF, 0xFF);
    __asm__ __volatile__("mov $0x3F8, %%dx; mov $'M', %%al; out %%al, %%dx" ::: "dx", "al");
    __asm__ __volatile__(
        "mov $0x3F8, %%dx\n"
        "mov $'B', %%al\n"
        "out %%al, %%dx\n"
        : : : "dx", "al"
    );
    /* Load IDT */
    /* Breadcrumb just before IDT install */
    __asm__ __volatile__("mov $0x3F8, %%dx; mov $'5', %%al; out %%al, %%dx" ::: "dx", "al");
    idt_install();
    /* Breadcrumb after IDT install */
    __asm__ __volatile__("mov $0x3F8, %%dx; mov $'6', %%al; out %%al, %%dx" ::: "dx", "al");
    __asm__ __volatile__(
        "mov $0x3F8, %%dx\n"
        "mov $'A', %%al\n"
        "out %%al, %%dx\n"
        : : : "dx", "al"
    );
    /* Remap PIC to vectors 0x20..0x2F so IRQs map to IDT entries 32..47 */
    pic_remap(0x20, 0x28);
    {
        serial_puts("[init] mapping heap pages (muted)\n");
        page_table_t* cur = vmm_get_current_page_table();
        if (cur) {
            const uint64_t heap_start = 0xFFFF800001000000ULL;
            const uint64_t heap_size = 4 * 1024 * 1024ULL;
                    for (uint64_t off = 0; off < heap_size; off += 4096) {
                    uint64_t paddr = paging_alloc_frame();
                    if (!paddr) break;
                    /* Prepare human-readable buffers for optional debug output */
                    char buf1[20];
                    char buf2[20];
                    const char *hex = "0123456789ABCDEF";
                    uint64_t v_tmp = heap_start + off;
                    buf1[0] = '0'; buf1[1] = 'x';
                    for (int i = 0; i < 16; ++i) { buf1[17 - i] = hex[v_tmp & 0xF]; v_tmp >>= 4; }
                    buf1[18] = '\r'; buf1[19] = '\0';
                    v_tmp = paddr;
                    buf2[0] = '0'; buf2[1] = 'x';
                    for (int i = 0; i < 16; ++i) { buf2[17 - i] = hex[v_tmp & 0xF]; v_tmp >>= 4; }
                    buf2[18] = '\r'; buf2[19] = '\0';
                    VMM_DEBUG_BLOCK({ serial_puts("[init] mapping heap vaddr="); serial_puts(buf1); serial_puts(" -> paddr="); serial_puts(buf2); serial_puts("\n"); });
                    int r = vmm_map_page(cur, heap_start + off, paddr, PTE_PRESENT | PTE_WRITE);
                    if (r != 0) {
                        VMM_DEBUG_BLOCK({ serial_puts("[init] vmm_map_page failed for "); serial_puts(buf1); serial_puts(" -> "); serial_puts(buf2); serial_puts("\n"); });
                        break;
                    }
                }
        }
    }
    debug_phase("before_heap_init");
    heap_init();
    debug_phase("after_heap_init");
    serial_puts("[init] heap_init complete\n");

    /* Initialize block cache and ATA driver */
    block_cache_init();
    block_init();
    ata_init();
    ata_register_block_device("ata0");
    
    /* Initialize filesystems now that heap is available */
#ifndef MINIMAL
    btrfs_init();
    devfs_init();
#endif

    /* Diagnostic block disabled while stabilizing IRQ delivery */
    if (0) {
        /* Previous diagnostics temporarily skipped */
    }

    /* Install IRQ handlers BEFORE initializing hardware */
    debug_phase("before_irq_install");
    serial_puts("[init] about to install IRQ handlers\n");
    /* Install timer IRQ handler (calls scheduler for preemptive multitasking) */
    idt_install_irq(0, timer_handler);
    serial_puts("[init] installed IRQ 0 handler (timer + scheduler)\n");
    idt_install_irq(1, keyboard_handler);
    serial_puts("[init] installed IRQ 1 handler\n");
    debug_phase("after_irq_install");

    /* Now initialize timer (PIT) */
    debug_phase("before_timer_init");
    serial_puts("[init] about to timer_init\n");
    /* Breadcrumb before timer init */
    __asm__ __volatile__("mov $0x3F8, %%dx; mov $'7', %%al; out %%al, %%dx" ::: "dx", "al");
    timer_init();
    /* Breadcrumb after timer init */
    __asm__ __volatile__("mov $0x3F8, %%dx; mov $'8', %%al; out %%al, %%dx" ::: "dx", "al");
    debug_phase("after_timer_init");
    serial_puts("[init] timer_init done\n");

    debug_phase("before_display_front_page");
    serial_puts("[init] about to display_front_page\n");
    __asm__ __volatile__("mov $0x3F8, %%dx; mov $'A', %%al; out %%al, %%dx" ::: "dx", "al");
    display_front_page();
    __asm__ __volatile__("mov $0x3F8, %%dx; mov $'a', %%al; out %%al, %%dx" ::: "dx", "al");
    debug_phase("after_display_front_page");
    serial_puts("[init] display_front_page done\n");
    /* If requested, halt here so the front page remains visible and the
     * VM does not proceed to enable interrupts or start the scheduler. */
    if (__halt_after_frontpage) {
        serial_puts("[init] halting after front page (debug mode)\n");
        /* Emit a COM1 breadcrumb so serial capture shows we reached the halt */
        __asm__ __volatile__("mov $0x3F8, %%dx; mov $'H', %%al; out %%al, %%dx" ::: "dx", "al");
        for (;;) {
            __asm__ __volatile__("cli; hlt");
        }
    }
    
    serial_puts("[init] about to unmask PIC (deferred)\n");
    /* Defer unmasking PIC until scheduler_bootstrap has installed
     * all necessary IRQ handlers and task stacks are ready. Keeping
     * PIC masked here avoids interrupts during the diagnostic dumps. */
    {
        uint8_t master_mask = 0xFF; /* keep master PIC masked */
        uint8_t slave_mask = 0xFF;  /* keep slave PIC masked */
        pic_set_masks(master_mask, slave_mask);
    }
    serial_puts("[init] PIC unmask deferred until scheduler start\n");
    
    console_set_color(VGA_LIGHTGREEN, VGA_BLACK);
    console_write("Kernel initialized. Starting shell...\n");

    /* Enable interrupts AFTER front page displayed */
    /* Emit guaranteed diagnostic bytes directly to COM1 (port 0x3F8)
     * using outb to avoid any C-level buffering or varargs issues. This
     * ensures we can observe a marker in the serial log before the
     * kernel enables interrupts. Then spin on a volatile flag so the VM
     * remains running and we can attach debuggers or inspect logs.
     */
    debug_phase("before_sti");
    serial_puts("[init] about to sti\n");
    __asm__ __volatile__(
        "mov $0x3F8, %%dx\n"
        "mov $'S', %%al\n"
        "out %%al, %%dx\n"
        "mov $'T', %%al\n"
        "out %%al, %%dx\n"
        "mov $'I', %%al\n"
        "out %%al, %%dx\n"
        : : : "dx", "al"
    );
    /* Volatile flag declared at file scope: set it via GDB to continue. */
    /* Spin while the flag is zero. This loop is before STI, so it won't be
     * interrupted; it's used only to keep the VM alive so we can inspect
     * serial output and attach a debugger. Set __debug_sti_continue to 1
     * from GDB to proceed. */
    /* Ensure continuation in automated runs */
    __debug_sti_continue = 1;
    while (!__debug_sti_continue) {
        __asm__ __volatile__("pause");
    }
    /* IDT/GDT diagnostic dump disabled here to avoid dereferencing
     * runtime addresses that may not be safely reachable during this
     * transitional boot phase. Enable detailed dumps under VMM_DEBUG
     * if you need to inspect descriptors. */
#if 0
    /* Diagnostic dump removed */
#endif

    /* Do not enable interrupts globally here; scheduler_start will set IF
     * in the task's RFLAGS when jumping to the first task. Enabling IF in
     * the current kernel context can cause immediate IRQs that preempt
     * the boot sequence and make debugging harder. */
    serial_puts("[init] deferring STI until scheduler_start\n");
    /* Raw breadcrumb to COM1 to detect reachability even if higher-level
     * serial prints are impacted by interrupt concurrency. */
    __asm__ __volatile__("mov $0x3F8, %%dx; mov $'G', %%al; out %%al, %%dx" ::: "dx", "al");

    /* Continue boot: start scheduler and proceed with normal initialization. */
    debug_phase("after_sti");
    serial_puts("[dbg] continuing boot: starting scheduler_bootstrap()\n");
    __asm__ __volatile__("mov $0x3F8, %%dx; mov $'S', %%al; out %%al, %%dx" ::: "dx", "al");
    /* Breadcrumb before scheduler bootstrap */
    __asm__ __volatile__("mov $0x3F8, %%dx; mov $'9', %%al; out %%al, %%dx" ::: "dx", "al");
    /* Insert a short busy-wait with a guaranteed COM1 marker so we can
     * observe the emitter right before the scheduler handoff. This helps
     * determine whether the scheduler call is reached and whether serial
     * output after the VGA dump is captured. Keep loop short to avoid
     * masking the real behavior too long. */
    __asm__ __volatile__("mov $0x3F8, %%dx; mov $'W', %%al; out %%al, %%dx" ::: "dx", "al");
    for (volatile uint32_t i = 0; i < 40000000u; ++i) { __asm__ __volatile__("pause"); }
    scheduler_bootstrap();
    /* Breadcrumb after scheduler bootstrap (should not return) */
    __asm__ __volatile__("mov $0x3F8, %%dx; mov $'0', %%al; out %%al, %%dx" ::: "dx", "al");
}

/* PLACEHOLDER - rest of code disabled for testing */
void btrfs_placeholder(void) {
    /* Placeholder left intentionally minimal during debugging. */
    return;
}
void scheduler_bootstrap(void) {
    task_t* idle = task_create("idle");
    task_set_entry(idle, idle_task);
    idle->priority = 1;

    task_t* t1 = task_create("blink");
    task_set_entry(t1, blinker_task);
    t1->priority = 20;
    task_set_usermode(t1);

    task_t* t2 = task_create("writer");
    task_set_entry(t2, writer_task);
    t2->priority = 15;
    task_set_usermode(t2);

    task_t* t3 = task_create("counter");
    task_set_entry(t3, counter_task);
    t3->priority = 10;
    task_set_usermode(t3);

    task_t* t4 = task_create("debug");
    task_set_entry(t4, debug_task);
    t4->priority = 5;

    task_t* sh = task_create("shell");
    task_set_entry(sh, shell_run);
    sh->priority = 30;

    serial_puts("[kernel] Starting scheduler (bootstrap)\r\n");
    /* Enable keyboard IRQ1 only; keep the known-bad timer IRQ0 masked. */
    __asm__ __volatile__("mov $0x3F8, %%dx; mov $'P', %%al; out %%al, %%dx" ::: "dx", "al");
    pic_set_masks(0xFD, 0xFF);
    __asm__ __volatile__("mov $0x3F8, %%dx; mov $'U', %%al; out %%al, %%dx" ::: "dx", "al");

    /* Dump VGA to serial so any VGA-only messages are captured */
    dump_vga_to_serial();

    /* Temporary pause to allow debugger attach: spin on a volatile flag
     * until a debugger sets `__gdb_pause_after_vga` to 1. We emit a COM1
     * breadcrumb so the serial capture shows we reached the pause point.
     */
    serial_puts("[dbg] pausing after VGA dump for debugger attach\n");
    __asm__ __volatile__("mov $0x3F8, %%dx; mov $'Z', %%al; out %%al, %%dx" ::: "dx", "al");
    /* Print a lightweight register snapshot to serial so we can inspect
     * the kernel state even if GDB attach fails. This includes stack and
     * frame pointers, CR3, and an approximate RIP via the builtin return
     * address. We also dump the first few words from the current stack. */
    {
        unsigned long rsp = 0, rbp = 0, cr3 = 0;
        void *rip = __builtin_return_address(0);
        __asm__ __volatile__("mov %%rsp, %0" : "=r" (rsp));
        __asm__ __volatile__("mov %%rbp, %0" : "=r" (rbp));
        __asm__ __volatile__("mov %%cr3, %0" : "=r" (cr3));
        /* Print hex strings using the same safe helper used earlier to
         * avoid varargs/formatting paths that might be fragile at this
         * early boot point. Emit unambiguous ASCII markers so the
         * serialized log reliably contains our debug dump. */
        serial_puts("\n===DBG_REG_START===\n");
        raw_com1_puts("\n===DBG_REG_START===\n");
        {
            char buf1[20]; char buf2[20]; char buf3[20]; char buf4[20];
            const char *hex = "0123456789ABCDEF";
            unsigned long v;
            v = rsp; buf1[0] = '0'; buf1[1] = 'x';
            for (int i = 0; i < 16; ++i) { buf1[17 - i] = hex[v & 0xF]; v >>= 4; }
            buf1[18] = '\r'; buf1[19] = '\0';
            v = rbp; buf2[0] = '0'; buf2[1] = 'x';
            for (int i = 0; i < 16; ++i) { buf2[17 - i] = hex[v & 0xF]; v >>= 4; }
            buf2[18] = '\r'; buf2[19] = '\0';
            v = (unsigned long)rip; buf3[0] = '0'; buf3[1] = 'x';
            for (int i = 0; i < 16; ++i) { buf3[17 - i] = hex[v & 0xF]; v >>= 4; }
            buf3[18] = '\r'; buf3[19] = '\0';
            v = cr3; buf4[0] = '0'; buf4[1] = 'x';
            for (int i = 0; i < 16; ++i) { buf4[17 - i] = hex[v & 0xF]; v >>= 4; }
            buf4[18] = '\r'; buf4[19] = '\0';

            /* Use a robust formatter to ensure fixed-width hex and clear separators */
            char fbuf[19];
            format_hex64(rsp, fbuf, sizeof(fbuf)); serial_puts("[DBG_REG] rsp="); serial_puts(fbuf);
            format_hex64(rbp, fbuf, sizeof(fbuf)); serial_puts(" rbp="); serial_puts(fbuf);
            format_hex64((unsigned long)rip, fbuf, sizeof(fbuf)); serial_puts(" rip="); serial_puts(fbuf);
            format_hex64(cr3, fbuf, sizeof(fbuf)); serial_puts(" cr3="); serial_puts(fbuf);
            serial_puts("\n");
        }
          /* Emit a simple COM1 marker so the serial trace shows progress
           * even if formatted prints are interrupted. */
       __asm__ __volatile__("mov $0x3F8, %%dx; mov $'Z', %%al; out %%al, %%dx" ::: "dx", "al");

        /* Kernel-mode backtrace via frame-pointer chain. This is a
         * fallback when GDB cannot attach; it walks %rbp and prints
         * return addresses into the serial log. */
        {
            unsigned long rbp_chain = rbp;
            serial_puts("\n===DBG_BT_START===\n");
            raw_com1_puts("\n===DBG_BT_START===\n");
            serial_puts("[DBG_BT]");
            raw_com1_puts("[DBG_BT]");
            for (int i = 0; i < 16; ++i) {
                if (!rbp_chain) break;
                /* Validate that rbp_chain points into a known kernel stack region
                 * before dereferencing. This avoids page faults or printing
                 * arbitrary user-space values. */
                unsigned long kbase = (unsigned long)kernel_stack;
                unsigned long ktop  = (unsigned long)kernel_stack_top;
                unsigned long ist_base = (unsigned long)ist1_stack;
                unsigned long ist_top  = (unsigned long)ist1_stack_top;
                if (!((rbp_chain >= kbase && rbp_chain < ktop) ||
                      (rbp_chain >= ist_base && rbp_chain < ist_top))) {
                    /* Frame pointer invalid — attempt a conservative fallback:
                     * scan the current stack for plausible return addresses
                     * inside the kernel ELF range (linked at ~1MB). */
                    serial_puts(" [BT-STOP:rbp_out_of_stack] attempting fallback scan\n");
                    raw_com1_puts(" [BT-STOP:rbp_out_of_stack] attempting fallback scan\n");
                    unsigned long scan_start = rsp;
                    unsigned long scan_end = rsp + 4096; /* scan next 4KB */
                    int found = 0;
                    for (unsigned long p = scan_start; p < scan_end; p += sizeof(unsigned long)) {
                        unsigned long v = *((unsigned long*)p);
                        /* plausible kernel-linked addresses often start at 0x00100000 */
                        if (v >= 0x00100000UL && v < 0x02000000UL) {
                            char fbuf3[19];
                            serial_puts(" [BT-FALLBACK]"); format_hex64(v, fbuf3, sizeof(fbuf3)); serial_puts(fbuf3);
                            raw_com1_putc(' '); raw_com1_hex64(v);
                            found++;
                            if (found >= 8) break;
                        }
                    }
                    serial_puts("\n");
                    raw_com1_putc('\n');
                    break;
                }
                /* Ensure alignment */
                if (rbp_chain & 0x7) {
                    serial_puts(" [BT-STOP:rbp_misaligned]\n");
                    raw_com1_puts(" [BT-STOP:rbp_misaligned]\n");
                    break;
                }
                unsigned long ret = *((unsigned long*)(rbp_chain + 8));
                if (!ret) break;
                /* Print via robust formatter */
                char fbuf2[19];
                serial_puts(" "); format_hex64(ret, fbuf2, sizeof(fbuf2)); serial_puts(fbuf2);
                raw_com1_putc(' ');
                raw_com1_hex64(ret);
                /* advance to previous frame */
                rbp_chain = *((unsigned long*)rbp_chain);
            }
            serial_puts("\n");
            raw_com1_putc('\n');
        }
    }

    while (!__gdb_pause_after_vga) {
        __asm__ __volatile__("pause");
    }

    /* Enable interrupts and start with kernel-mode debug task so we can
     * observe timer IRQs and scheduler breadcrumbs before transitioning
     * into user-mode tasks. */
    __asm__ __volatile__("sti");
    __asm__ __volatile__("mov $0x3F8, %%dx; mov $'s', %%al; out %%al, %%dx" ::: "dx", "al");
    scheduler_start(sh);
}