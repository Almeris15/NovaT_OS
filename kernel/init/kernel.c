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
#include <drivers/block.h>
#include <drivers/block_cache.h>
#include <fs/btrfs.h>
#include "boot_contract.h"
#include "shell.h"
#include <task/signal.h>
#include <fs/devfs.h>
#include <mm/cow.h>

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

/* Forward declaration for the bootstrap that creates tasks and starts scheduler */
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
    vmm_init();

    /* Ensure PIC is masked before we touch IDT to avoid spurious IRQs
     * arriving before the CPU has a valid IDTR. */
    pic_set_masks(0xFF, 0xFF);

    /* Load IDT */
    idt_install();

    /* Remap PIC to vectors 0x20..0x2F so IRQs map to IDT entries 32..47 */
    pic_remap(0x20, 0x28);

    {
        serial_puts("[init] mapping heap pages\n");
        page_table_t* cur = vmm_get_current_page_table();
        if (cur) {
            const uint64_t heap_start = 0xFFFF800001000000ULL;
            const uint64_t heap_size = 256 * 1024ULL;
            for (uint64_t off = 0; off < heap_size; off += 4096) {
                uint64_t paddr = paging_alloc_frame();
                if (!paddr) break;
                int r = vmm_map_page(cur, heap_start + off, paddr, PTE_PRESENT | PTE_WRITE);
                if (r != 0) {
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
    serial_puts("[init] about to btrfs_init\n");
    btrfs_init();
    serial_puts("[init] about to devfs_init\n");
    devfs_init();
#endif

    /* Install IRQ handlers BEFORE initializing hardware */
    serial_puts("[init] about to install IRQ handlers\n");
    /* Install timer IRQ handler (calls scheduler for preemptive multitasking) */
    idt_install_irq(0, timer_handler);
    serial_puts("[init] installed IRQ 0 handler (timer + scheduler)\n");
    idt_install_irq(1, keyboard_handler);
    serial_puts("[init] installed IRQ 1 handler\n");

    /* Now initialize timer (PIT) */
    serial_puts("[init] about to timer_init\n");
    timer_init();
    serial_puts("[init] timer_init done\n");

    serial_puts("[init] about to display_front_page\n");
    display_front_page();
    serial_puts("[init] display_front_page done\n");

    /* If requested, halt here so the front page remains visible and the
     * VM does not proceed to enable interrupts or start the scheduler. */
    if (__halt_after_frontpage) {
        serial_puts("[init] halting after front page (debug mode)\n");
        for (;;) {
            __asm__ __volatile__("cli; hlt");
        }
    }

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

    /* Continue boot: start scheduler and proceed with normal initialization. */
    serial_puts("[dbg] continuing boot: starting scheduler_bootstrap()\n");
    scheduler_bootstrap();
    /* Breadcrumb after scheduler bootstrap (should not return) */
    __asm__ __volatile__("mov $0x3F8, %%dx; mov $'0', %%al; out %%al, %%dx" ::: "dx", "al");
}

void scheduler_bootstrap(void) {
    task_t* idle = task_create("idle");
    task_set_entry(idle, idle_task);
    idle->priority = 1;

    task_t* t1 = task_create("blink");
    task_set_entry(t1, blinker_task);
    t1->priority = 20;

    task_t* t2 = task_create("writer");
    task_set_entry(t2, writer_task);
    t2->priority = 15;

    task_t* t3 = task_create("counter");
    task_set_entry(t3, counter_task);
    t3->priority = 10;

    task_t* sh = task_create("shell");
    task_set_entry(sh, shell_run);
    sh->priority = 30;

    serial_puts("[kernel] Starting scheduler (bootstrap)\r\n");
    /* Enable keyboard IRQ1 only; keep the known-bad timer IRQ0 masked. */
    pic_set_masks(0xFD, 0xFF);

    serial_puts("[kernel] Starting scheduler tasks...\r\n");
    /* Enable interrupts and start with kernel-mode tasks. */
    __asm__ __volatile__("sti");
    scheduler_start(sh);
}