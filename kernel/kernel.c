#include <stddef.h>
#include <stdint.h>
#include "console.h"
#include "framebuffer.h"
#include "debug.h"
#include "paging.h"
#include "timer.h"
#include "heap.h"
#include "keyboard.h"
#include "task.h"
#include "idt.h"
#include "serial.h"
#include "panic.h"
#include "syscall.h"
#include "vmm.h"
#include "drivers/ata.h"
#include "fs/btrfs.h"
#include "shell.h"
#include "signal.h"
#include "fs/devfs.h"
#include "cow.h"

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

static void debug_task(void) {
    for (;;) {
        serial_printf("[debug] System running, tasks=%d\n", 4);
        timer_sleep_ms(2000);
    }
}

void kmain(void) {
    /* Initialize framebuffer - VESA info passed from bootloader at 0x7E00 */
    framebuffer_info_t fb_info;
    fb_info.base = (uint32_t*)0xFD000000;  /* Linear framebuffer address from VESA */
    fb_info.width = 1024;
    fb_info.height = 768;
    fb_info.pitch = 1024 * 4;
    fb_info.bpp = 32;
    framebuffer_init(&fb_info);
    
    console_init();
    debug_init();
    LOG_INFO("NovaT OS booting...");
    
    serial_init();
    paging_init_allocator();
    LOG_DEBUG("Paging allocator initialized");
    
    heap_init();
    LOG_DEBUG("Heap allocator initialized");
    
    vmm_init();
    LOG_DEBUG("Virtual memory manager initialized");
    
    /* Initialize Copy-on-Write subsystem */
    cow_init();
    LOG_DEBUG("Copy-on-Write subsystem initialized");
    
    keyboard_init();
    LOG_DEBUG("Keyboard initialized");
    
    /* Initialize device filesystem */
    devfs_init();
    LOG_DEBUG("Device filesystem initialized");
    
        /* Initialize storage + filesystem (best-effort) */
        console_set_color(VGA_YELLOW, VGA_BLACK);
        console_write("\nInitializing Storage + Filesystem...\n");
        ata_init();
        ata_register_block_device("ata0");
        btrfs_init();
        if (btrfs_mount("ata0") == 0) {
            console_set_color(VGA_LIGHTGREEN, VGA_BLACK);
            console_write("\xE2\x9C\x93 Filesystem Mounted (Btrfs)\n");
            btrfs_inode_item_t root_stat;
            if (btrfs_stat("/", &root_stat) == 0) {
                serial_printf("[fs] Root inode size=%d bytes, mode=0x%x\n", (uint64_t)root_stat.size, (uint32_t)root_stat.mode);
            }
        } else {
            console_set_color(VGA_LIGHTRED, VGA_BLACK);
            console_write("\xE2\x9D\x8C Filesystem mount failed\n");
        }

    
    /* Title */
    console_set_color(VGA_LIGHTCYAN, VGA_BLACK);
    console_write("=== NovaT 64-bit Kernel ===\n");
    
    /* Status */
    console_set_color(VGA_LIGHTGREEN, VGA_BLACK);
    console_write("✓ Boot Complete\n");
    console_write("✓ Long Mode ENABLED\n");
    console_write("✓ GDT + IDT Active\n");
    console_write("✓ Paging Allocator Ready\n");
    console_write("✓ Heap Allocator Ready\n");
    
    /* Initialize timer */
    console_set_color(VGA_YELLOW, VGA_BLACK);
    console_write("\nInitializing Timer (PIT)...\n");
    timer_init();
    console_set_color(VGA_LIGHTGREEN, VGA_BLACK);
    console_write("✓ Timer @ 100 Hz\n");
    
    /* Initialize keyboard */
    console_set_color(VGA_YELLOW, VGA_BLACK);
    console_write("\nInitializing Keyboard...\n");
    idt_install_irq(1, keyboard_handler);
    console_set_color(VGA_LIGHTGREEN, VGA_BLACK);
    console_write("✓ Keyboard IRQ1 Ready\n");

    /* Hook timer IRQ0 for scheduling */
    idt_install_irq(0, timer_handler);
    
    /* Initialize syscall interface */
    syscall_init();
    
    /* Initialize signal subsystem */
    signal_init();
    
    /* Memory info */
    console_set_color(VGA_LIGHTBLUE, VGA_BLACK);
    console_write("\nMemory:\n");
    uint32_t free = paging_free_frames();
    console_write("  Free frames: ");
    /* Simple number print */
    char buf[16] = {0};
    uint32_t val = free;
    int idx = 0;
    while (val > 0) {
        buf[idx++] = '0' + (val % 10);
        val /= 10;
    }
    for (int i = idx - 1; i >= 0; i--) {
        console_putchar(buf[i]);
    }
    console_write("\n");
    
    /* Create tasks */
    task_t* idle = task_create("idle");
    task_set_entry(idle, idle_task);
    idle->priority = 1;
    /* Idle stays in kernel mode */

    task_t* t1 = task_create("blink");
    task_set_entry(t1, blinker_task);
    t1->priority = 20;
    task_set_usermode(t1);  /* Run in user mode */

    task_t* t2 = task_create("writer");
    task_set_entry(t2, writer_task);
    t2->priority = 15;
    task_set_usermode(t2);  /* Run in user mode */
    
    task_t* t3 = task_create("counter");
    task_set_entry(t3, counter_task);
    t3->priority = 10;
    task_set_usermode(t3);  /* Run in user mode */
    
    task_t* t4 = task_create("debug");
    task_set_entry(t4, debug_task);
    t4->priority = 5;
    /* Debug stays in kernel mode for serial access */

    task_t* sh = task_create("shell");
    task_set_entry(sh, shell_run);
    sh->priority = 30; /* interactive priority */
    
    serial_puts("[kernel] Starting scheduler with 4 tasks (3 user-mode)\n");

    /* Enable interrupts and start scheduler with first task */
    __asm__ __volatile__("sti");
    scheduler_start(t1);
}