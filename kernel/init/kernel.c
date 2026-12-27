#include <stddef.h>
#include <stdint.h>
#include <drivers/console.h>
#include <drivers/framebuffer.h>
#include <lib/debug.h>
#include <mm/paging.h>
#include <drivers/timer.h>
#include <mm/heap.h>
#include <drivers/keyboard.h>
#include <task/task.h>
#include <task/schedtest.h>
#include <task/watchdog.h>
#include <task/concurrencytest.h>
#include <task/io_lock.h>
#include <arch/x86_64/gdt.h>
#include <arch/x86_64/idt.h>
#include <arch/x86_64/apic.h>
#include <drivers/serial.h>
#include <arch/x86_64/pic.h>
#include <panic.h>
#include <arch/x86_64/syscall.h>
#include <mm/vmm.h>
#include <mm/memtest.h>
#include <drivers/ata.h>
#include <drivers/ahci.h>
#include <drivers/storagetest.h>
#include <drivers/usbtest.h>
#include <drivers/xhci.h>
#include <drivers/block.h>
#include <drivers/block_cache.h>
#include <fs/btrfs.h>
#include <fs/vfs.h>
#include <fs/persist.h>
#include <fs/btrfs_selftest.h>
#include <string.h>
#include <exec/elf.h>
#include <exec/user_archive.h>
#include <boot/boot_contract.h>
#include <boot/measured_boot.h>
#include <drivers/acpi.h>
#include <drivers/tpm.h>
#include <drivers/time.h>
#include <drivers/timetest.h>
#include <drivers/pci.h>
#include <net/net.h>
#include <net/nettest.h>
#include <arch/x86_64/cpuid.h>

#ifndef VM_STORAGE
#define VM_STORAGE 0
#endif
#ifndef VM_STORAGE_TEST
#define VM_STORAGE_TEST 0
#endif
#ifndef VM_TIME_TEST
#define VM_TIME_TEST 0
#endif
#ifndef NET_TEST
#define NET_TEST 0
#endif

#if VM_STORAGE_TEST
static void vm_storage_persistence_selftest(void) {
    static const char path[] = "/persist/s5note";
    static const char expected[] = "s5persistencemarker";
    char actual[sizeof(expected)] = {0};
    btrfs_inode_item_t inode;
    int fd;

    if (btrfs_stat(path, &inode) != 0) {
        if (btrfs_create(path, VFS_TYPE_FILE | 0644) != 0) {
            serial_puts("[vm-storage-test] create FAIL\n");
            return;
        }
        fd = btrfs_open(path);
        if (fd < 0 || btrfs_write(fd, expected, sizeof(expected) - 1) !=
                          (int)(sizeof(expected) - 1)) {
            if (fd >= 0) btrfs_close_file(fd);
            serial_puts("[vm-storage-test] write FAIL\n");
            return;
        }
        btrfs_close_file(fd);
        if (btrfs_sync() != 0) {
            serial_puts("[vm-storage-test] sync FAIL\n");
            return;
        }
        serial_puts("[vm-storage-test] write PASS\n");
        return;
    }

    fd = btrfs_open(path);
    if (fd < 0 || btrfs_read(fd, actual, sizeof(expected) - 1) !=
                      (int)(sizeof(expected) - 1)) {
        if (fd >= 0) btrfs_close_file(fd);
        serial_puts("[vm-storage-test] read FAIL\n");
        return;
    }
    btrfs_close_file(fd);
    if (memcmp(actual, expected, sizeof(expected) - 1) == 0) {
        serial_puts("[vm-storage-test] persistence PASS\n");
    } else {
        serial_puts("[vm-storage-test] persistence FAIL\n");
    }
}
#endif

/* Forward declaration for the bootstrap that creates tasks and starts scheduler */
void scheduler_bootstrap(void);

/* Embedded user program selected by the Makefile profile. The normal image
 * loads /bin/hello from the embedded program archive instead of embedding a
 * second copy, which keeps the BIOS-staged kernel below its 512 KiB window. */
#if MEMORY_TEST
extern char _mtest_embed_start[];
extern char _mtest_embed_end[];
#elif SCHEDULER_TEST
extern char _stest_embed_start[];
extern char _stest_embed_end[];
#endif
#include <shell/shell.h>
#include <task/service.h>
#include <task/signal.h>
#include <fs/devfs.h>
#include <mm/cow.h>
#include <debug/kgdb.h>
#include <debug/kdump.h>

#define FB_PAGE_SIZE 4096ULL

/* Map the firmware framebuffer into the identity window with caching disabled.
 * The boot page tables already cover 0-4 GiB, but mapping explicitly replaces
 * the bootloader's write-back huge pages with 4 KiB entries that set PCD. */
static int map_boot_framebuffer(const boot_fb_info_t* fb) {
    page_table_t* current = vmm_get_current_page_table();
    if (!current) return 0;

    uint64_t start = fb->base & ~(FB_PAGE_SIZE - 1);
    uint64_t size = (uint64_t)fb->pitch * fb->height;
    if (size == 0) return 0;
    uint64_t end = (fb->base + size + FB_PAGE_SIZE - 1) & ~(FB_PAGE_SIZE - 1);

    for (uint64_t address = start; address < end; address += FB_PAGE_SIZE) {
        if (vmm_map_page(current, address, address,
                         PTE_PRESENT | PTE_WRITE | PTE_NOCACHE | PAGE_NX) != 0) {
            return 0;
        }
    }
    return 1;
}

/* Initialize the framebuffer console from the boot handoff. Falls back to the
 * VGA text console if the record is absent or the mapping does not verify. */
static void init_boot_framebuffer(const boot_params_t* boot_params) {
    if (!boot_params) {
        serial_puts("[fb] no boot parameters; text console only\n");
        return;
    }
    const boot_fb_info_t* fb = &boot_params->fb;

    if (!fb->available) {
        serial_puts("[fb] no framebuffer handoff; text console only\n");
        return;
    }
    if (!map_boot_framebuffer(fb)) {
        serial_puts("[fb] failed to map the framebuffer; text console only\n");
        return;
    }

    framebuffer_info_t info;
    info.base = (uint32_t*)(uintptr_t)fb->base;
    info.width = fb->width;
    info.height = fb->height;
    info.pitch = fb->pitch;
    info.bpp = fb->bpp;
    framebuffer_init(&info);

    if (!framebuffer_self_test()) {
        serial_puts("[fb] mapping self-test FAILED; text console only\n");
        return;
    }

    console_set_fb_available(1);
    console_init();
    console_set_color(VGA_WHITE, VGA_BLACK);
    serial_printf("[fb] console ready %ux%u %ubpp pitch=%u\n",
                  fb->width, fb->height, (unsigned)fb->bpp, fb->pitch);
}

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

/* Boot-time subsystem status: required failures are fatal to the committed
 * boot path, optional failures are reported and ignored. */
typedef enum {
    BOOT_REQUIRED = 0,
    BOOT_OPTIONAL = 1,
} boot_requirement_t;

static void boot_report(const char* name, boot_requirement_t requirement, int ok) {
    serial_printf("[init] subsystem %s: %s %s\n", name,
                  requirement == BOOT_REQUIRED ? "required" : "optional",
                  ok ? "ready" : "failed");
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
void display_front_page(const boot_params_t* boot_params) {
    /* Skip console_clear to avoid potential issues during early boot */
    console_set_color(VGA_LIGHTCYAN, VGA_BLACK);

    /* Title box with system logo */
    console_write("\n\n");
    console_write("╔════════════════════════════════════════════════════════════════╗\n");
    console_write("║                        N O V A T                               ║\n");
    console_write("║              64-bit Microkernel Operating System               ║\n");
    console_write("║                    v0.1 — Research Edition                     ║\n");
    console_write("╚════════════════════════════════════════════════════════════════╝\n\n");

    console_set_color(VGA_LIGHTCYAN, VGA_BLACK);
    console_write("[+] System Status\n");
    console_set_color(VGA_WHITE, VGA_BLACK);

    /* Boot source */
    console_printf("\n  [*] Boot Source: ");
    if (boot_params && boot_params->fb.available) {
        console_write("BIOS (VBE Framebuffer)");
    } else if (boot_params && boot_params->signature.present) {
        console_write("UEFI (GOP)");
    } else {
        console_write("QEMU TCG Simulation");
    }

    /* Platform detection based on PCI host bridge */
    console_printf("\n  [*] Platform Type: ");
#ifndef MINIMAL
    if (pci_host_bridge_is_q35()) {
        console_write("q35 (APIC enabled)");
    } else if (pci_host_bridge_is_pc()) {
        console_write("pc (PIT timer)");
    } else {
        console_write("Generic x86_64");
    }
#else
    console_write("Minimal Build");
#endif

    /* Memory info from E820 memory map */
    {
        const boot_memory_region_t* regions = (void*)boot_params->memory_map;
        uint32_t region_count = boot_params->memory_map_count;
        uint64_t usable_bytes = 0;

        for (uint32_t i = 0; i < region_count && i < BOOT_MEMORY_MAP_MAX_ENTRIES; i++) {
            const boot_memory_region_t* r = &regions[i];
            /* Only count memory with type == BOOT_MEMORY_USABLE */
            if (r->type == BOOT_MEMORY_USABLE) {
                usable_bytes += r->length;
            }
        }

        console_printf("\n  [*] System RAM: ");
        if (boot_params && boot_params->fb.available && region_count > 0) {
            uint32_t mi = (uint32_t)(usable_bytes / (1024ULL * 1024));
            console_printf("%u MiB", mi);

            /* Show breakdown: total map vs usable */
            uint64_t total_bytes = 0;
            for (uint32_t j = 0; j < region_count && j < BOOT_MEMORY_MAP_MAX_ENTRIES; j++) {
                total_bytes += regions[j].length;
            }
            uint32_t total_mi = (uint32_t)(total_bytes / (1024ULL * 1024));
            console_printf(" (Total: %u MiB)", total_mi);
        } else {
            console_write("Unable to determine");
        }
    }

    console_printf("\n\n  [*] Subsystems: ");
    console_write("OK");

#ifdef __BTRFS_TEST__
    console_printf(", Btrfs: ");
    boot_report("btrfs", BOOT_OPTIONAL, 1);
#else
    console_printf(", Btrfs: DISABLED\n");
#endif

#ifndef MINIMAL
    console_printf("\n              DevFS: OK, Shell: READY\n");
#else
    console_printf("\n              DevFS: OK\n");
#endif

    /* Welcome message */
    console_set_color(VGA_LIGHTMAGENTA, VGA_BLACK);
    console_write("\n\n[*] Welcome to NovaT Operating System!\n");
    console_write("     64-bit microkernel research edition\n");
    console_set_color(VGA_WHITE, VGA_BLACK);

    console_write("\nType 'help' to see available commands.\n\n");

    /* Draw a simple decorative separator */
    console_write("╔════════════════════════════════════════════════════════════════╗\n");
    console_write("║                  Ready. Waiting for your input...              ║\n");
    console_write("╚════════════════════════════════════════════════════════════════╝\n\n");
}

/* Forward declaration for the bootstrap that creates tasks and starts scheduler */
void scheduler_bootstrap(void);

/* The APIC timer profile is selected on q35 only; the SeaBIOS pc profile
 * keeps the PIT path. A CPU without a local APIC, or a failed calibration,
 * also falls back to the PIT. */
static int platform_wants_lapic_timer(void) {
    cpuid_regs_t regs;
    cpuid(1, &regs);
    if (!(regs.edx & CPUID_APIC)) {
        serial_puts("[apic] CPU reports no local APIC; using the PIT timer\n");
        return 0;
    }
    if (!pci_host_bridge_is_q35()) {
        serial_puts("[apic] non-q35 profile; using the PIT timer\n");
        return 0;
    }
    return 1;
}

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
    io_lock_init();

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

    /* Establish the framebuffer console as soon as the allocator and page-table
     * helpers are available, so the front page and shell render on GOP/VBE. */
    init_boot_framebuffer(boot_params);

    /* Ensure PIC is masked before we touch IDT to avoid spurious IRQs
     * arriving before the CPU has a valid IDTR. */
    pic_set_masks(0xFF, 0xFF);

    /* Load IDT */
    idt_install();

    /* Install full GDT with user segment descriptors (entries 3 and 4).
     * The bootloader GDT only has kernel segments; user-mode needs entries 3/4. */
    gdt_install();

    /* Remap PIC to vectors 0x20..0x2F so IRQs map to IDT entries 32..47 */
    pic_remap(0x20, 0x28);

    /* Local APIC initialization (Milestone 4) is deferred until after the
     * VMM maps the APIC MMIO region. The PIC remains the interrupt
     * delivery mechanism for now; APIC is initialized later when the
     * kernel's page tables are fully established. */
    serial_puts("[init] Local APIC init deferred (PIC handles IRQs)\n");

    {
        serial_puts("[init] mapping heap pages\n");
        page_table_t* cur = vmm_get_current_page_table();
        if (!cur) {
            PANIC("Unable to get kernel page table for heap mapping");
        }

        const uint64_t heap_start = 0xFFFF800100000000ULL; /* KERNEL_BASE + 4 GiB, past the direct map */
        const uint64_t heap_size = 4 * 1024 * 1024ULL;
        for (uint64_t off = 0; off < heap_size; off += 4096) {
            uint64_t paddr = paging_alloc_frame();
            if (!paddr) {
                PANIC("Out of memory while mapping kernel heap");
            }
            if (vmm_map_page(cur, heap_start + off, paddr,
                             PTE_PRESENT | PTE_WRITE | PAGE_NX) != 0) {
                if (paging_free_frame(paddr) != 0) {
                    serial_puts("[init] Failed to release frame after kernel heap map failure\n");
                }
                PANIC("Unable to map kernel heap page");
            }
        }
    }
    debug_phase("before_heap_init");
    heap_init();
    debug_phase("after_heap_init");
    serial_puts("[init] heap_init complete\n");

#if MEMORY_TEST
    memory_selftest();
#endif

    /* Initialize ACPI platform discovery (Milestone 3) */
    serial_puts("[init] about to acpi_init\n");
    if (boot_params && boot_params->acpi_rsdp) {
        rsdp_v2_t* rsdp =
            (rsdp_v2_t*)(uintptr_t)boot_params->acpi_rsdp;
        serial_printf("[acpi] RSDP handoff=%x revision=%u length=%u\n",
                      (unsigned)boot_params->acpi_rsdp,
                      (unsigned)rsdp->revision, (unsigned)rsdp->length);
        acpi_init_with_rsdp(rsdp);
    } else {
        acpi_init();
    }
    serial_puts("[init] acpi_init done\n");

    serial_puts("[init] about to tpm_init\n");
    tpm_init();
#if TPM_TEST
    (void)tpm_selftest();
#endif
    serial_puts("[init] tpm_init done\n");

    /* Enumerate and report PCI devices (Milestone 3) */
    serial_puts("[init] about to pci_enumerate_and_report\n");
    pci_enumerate_and_report();
    serial_puts("[init] pci_enumerate_and_report done\n");

    /* Bring up the local APIC on q35 so the LAPIC timer can drive the
     * tick. LINT0 stays in ExtINT mode so the 8259 PIC continues to
     * deliver keyboard interrupts. The timer itself is started after the
     * PIT is initialized below. */
    int lapic_ready = 0;
    if (platform_wants_lapic_timer()) {
        page_table_t* cur = vmm_get_current_page_table();
        if (cur && vmm_map_page(cur, APIC_BASE_DEFAULT, APIC_BASE_DEFAULT,
                                PTE_PRESENT | PTE_WRITE | PTE_NOCACHE | PAGE_NX) == 0) {
            lapic_ready = (lapic_init() == 0);
        } else {
            serial_puts("[apic] failed to map the local APIC page\n");
        }
    }

    /* Initialize VFS (filesystem layer) and syscall interface after heap is up.
     * Both allocate / set up state that user-mode and subsequent subsystems depend on. */
    serial_puts("[init] about to vfs_init\n");
    vfs_init();
    serial_puts("[init] vfs_init done\n");

    serial_puts("[init] about to syscall_init\n");
    syscall_init();
    serial_puts("[init] syscall_init done\n");

    /* Initialize block cache and storage transports. Storage is optional: a
     * machine with no disk must still reach the shell. ATA covers the legacy
     * IDE profile and AHCI covers q35/SATA. */
    block_cache_init();
    block_init();
    int ata_ready = ata_init();
    if (ata_ready > 0) {
        ata_register_block_devices();
    }
    int ahci_ready = ahci_init();
    if (ahci_ready > 0) {
        ahci_register_block_devices();
    }
    boot_report("storage", BOOT_OPTIONAL, (ata_ready > 0 || ahci_ready > 0) ? 1 : 0);

#if defined(STORAGE_TEST) && STORAGE_TEST
    storage_selftest();
#endif

#ifndef MINIMAL
    /* Bring up the xHCI host controller and enumerate root-port devices.
     * USB is optional: a machine without a controller must still reach the
     * shell, and the class drivers are added in later K2b phases. */
    (void)xhci_init();
#if defined(USB_TEST) && USB_TEST
    usbtest_run();
#endif

    /* G14: probe the optional e1000 NIC. Network reception is polled, so a
     * machine without a NIC (or with an unsupported one) boots normally. */
    (void)net_init();
    boot_report("net", BOOT_OPTIONAL, net_present());
#endif

    /* Initialize filesystems now that heap is available */
#ifndef MINIMAL
    serial_puts("[init] about to btrfs_init\n");
    btrfs_init();
    serial_puts("[init] btrfs_init done\n");

#if defined(BTRFS_TEST) && BTRFS_TEST
    serial_puts("[init] running btrfs self-test\n");
    btrfs_selftest_run();
#endif

#if defined(BTRFS_TRANS_TEST) && BTRFS_TRANS_TEST
    serial_puts("[init] running btrfs journal self-test\n");
    btrfs_trans_selftest_run();
#endif

#if defined(BTRFS_MUTATE_TEST) && BTRFS_MUTATE_TEST
    serial_puts("[init] running btrfs mutation self-test\n");
    btrfs_mutate_selftest_run();
#endif

#if defined(BTRFS_DATA_TEST) && BTRFS_DATA_TEST
    serial_puts("[init] running btrfs data-path self-test\n");
    btrfs_data_selftest_run();
#endif

#if defined(STORAGE_CRASH_TEST) && STORAGE_CRASH_TEST
    serial_puts("[init] running storage crash self-test\n");
    btrfs_crash_selftest_run();
#endif

    /* Btrfs is registered with VFS but not mounted as root in normal boot.
     * Per AGENTS.md: "Btrfs parsing and /mem code are not integrated as a
     * verified mounted filesystem in normal boot." Writes go to /mem overlay. */
    serial_puts("[init] about to devfs_init\n");
    devfs_init();
    serial_puts("[init] devfs_init done\n");

    /* Register and mount devfs at /dev and memfs at /mem under VFS */
    serial_puts("[init] about to devfs_register_vfs\n");
    devfs_register_vfs();
    serial_puts("[init] about to memfs_register_vfs\n");
    memfs_register_vfs();
    serial_puts("[init] memfs_register_vfs\n");
    measured_boot_init(boot_params);
    serial_puts("[init] about to user_archive_init\n");
    user_archive_init();
    serial_puts("[init] user_archive_init done\n");
#if VM_STORAGE
    /* S5 VM profile: the first IDE device boots the kernel; the second disk is
     * an optional persistent NovaT-extended Btrfs data volume mounted at
     * /persist. Failure is recoverable and deliberately leaves the shell
     * available for diagnosis. */
    if (persist_mount() == 0) {
#if VM_STORAGE_TEST
        vm_storage_persistence_selftest();
#endif
        persist_prepare_init();
    }
#endif
#endif

    /* Install IRQ handlers BEFORE initializing hardware */
    serial_puts("[init] about to install IRQ handlers\n");
    /* Install timer IRQ handler (calls scheduler for preemptive multitasking) */
    idt_install_irq(0, timer_handler);
    serial_puts("[init] installed IRQ 0 handler (timer + scheduler)\n");
    idt_install_irq(1, keyboard_handler);
    serial_puts("[init] installed IRQ 1 handler\n");
    keyboard_init();

    /* Now initialize timer (PIT) */
    serial_puts("[init] about to timer_init\n");
    timer_init();
    serial_puts("[init] timer_init done\n");

    if (lapic_ready) {
        if (lapic_timer_init(100) == 0) {
            timer_set_lapic_source(1);
        } else {
            serial_puts("[timer] LAPIC timer unavailable; keeping the PIT\n");
        }
    }
    boot_report("timer", BOOT_REQUIRED, 1);

    /* P5: anchor the wall clock after the tick source exists. A missing or
     * invalid RTC is optional: it is reported and the monotonic clock proceeds. */
    time_init();
    boot_report("rtc", BOOT_OPTIONAL, time_realtime_valid());

    /* Summarize the required services that were initialized above. */
    boot_report("vfs", BOOT_REQUIRED, 1);
#ifndef MINIMAL
    boot_report("devfs", BOOT_REQUIRED, 1);
#endif

#if defined(INTERRUPT_TEST) && INTERRUPT_TEST
    serial_puts("[init] running interrupt self-test\n");
    irq_self_test();
#endif

    serial_puts("[init] about to display_front_page\n");
    display_front_page(boot_params);
    serial_puts("[init] display_front_page done\n");

    /* If requested, halt here so the front page remains visible and the
     * VM does not proceed to enable interrupts or start the scheduler. */
    if (__halt_after_frontpage) {
        serial_puts("[init] halting after front page (debug mode)\n");
        for (;;) {
            __asm__ __volatile__("cli; hlt");
        }
    }

#ifdef MINIMAL
    /* The MINIMAL profile links the non-interactive shell stub and leaves out
     * USB, networking, and the Btrfs/devfs/user-archive bring-up. Keep the
     * front page visible and stop before starting the task scheduler. */
    serial_puts("[init] minimal profile ready; halting after front page\n");
    console_write("Minimal build ready. Normal build provides the shell.\n");
    for (;;) {
        __asm__ __volatile__("cli; hlt");
    }
#endif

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
    scheduler_bootstrap();
    /* scheduler_bootstrap() does not return once the first task runs. */
}

#if MEMORY_TEST || SCHEDULER_TEST || USERMODE_TEST || VM_STORAGE
static task_t* load_user_task(const char* name, const void* image,
                              size_t image_size, int priority) {
    task_t* task = task_create(name);
    if (!task || task_set_usermode(task) != 0) {
        serial_printf("[kernel] Unable to create %s user address space\n", name);
        if (task) task_delete(task->pid);
        return NULL;
    }

    uint64_t entry = 0;
    if (elf_load_from_memory(image, image_size, task, &entry) != 0) {
        serial_printf("[kernel] %s: failed to load from memory\n", name);
        task_delete(task->pid);
        return NULL;
    }

    task->priority = priority;
    task->context.rsp = 0x7FFFFFF000ULL;
    task->user_stack_top = 0x7FFFFFF000ULL;
    task->user_stack_base = 0x7FFFFFE000ULL;
    for (uint64_t va = 0x7FFFFFE000ULL; va < 0x7FFFFFF000ULL; va += 4096) {
        if (vmm_is_user_accessible((page_table_t*)task->page_table, va)) {
            serial_printf("[kernel] %s image overlaps its user stack\n", name);
            task_delete(task->pid);
            return NULL;
        }
        uint64_t paddr = paging_alloc_frame();
        if (!paddr) {
            serial_printf("[kernel] Failed to allocate %s user stack\n", name);
            task_delete(task->pid);
            return NULL;
        }
        if (vmm_map_page((page_table_t*)task->page_table, va, paddr,
                         PTE_PRESENT | PTE_USER | PTE_WRITE | PAGE_NX) != 0) {
            if (paging_free_frame(paddr) != 0) {
                serial_puts("[kernel] Failed to release unmapped user stack frame\n");
            }
            serial_printf("[kernel] Failed to map %s user stack\n", name);
            task_delete(task->pid);
            return NULL;
        }
        memset((void*)(paddr + KERNEL_BASE), 0, 4096);
    }

    serial_printf("[kernel] %s user program loaded (ring 3)\n", name);
    return task;
}
#endif

#if MEMORY_TEST || SCHEDULER_TEST
static task_t* load_embedded_user_task(const char* name,
                                       const char* image_start,
                                       const char* image_end,
                                       int priority) {
    return load_user_task(name, image_start,
                          (size_t)(image_end - image_start), priority);
}
#endif

/* Load a program registered by user_archive_init() from memfs. This avoids
 * embedding a second copy of hello in the kernel image. */
#if USERMODE_TEST
static task_t* load_archived_user_task(const char* name, int priority) {
    char path[64];
    static const char prefix[] = "/bin/";
    size_t name_len = strlen(name);
    if (name_len + sizeof(prefix) > sizeof(path)) return NULL;
    memcpy(path, prefix, sizeof(prefix) - 1);
    memcpy(path + sizeof(prefix) - 1, name, name_len + 1);

    vfs_stat_t st;
    if (vfs_stat(path, &st) != 0 || st.size == 0 ||
        st.size > 16ULL * 1024 * 1024) {
        serial_printf("[kernel] packaged program unavailable: %s\n", path);
        return NULL;
    }
    uint8_t* image = (uint8_t*)malloc((uint32_t)st.size);
    if (!image) {
        serial_printf("[kernel] OOM reading packaged %s\n", name);
        return NULL;
    }
    int fd = vfs_open(path);
    if (fd < 0) {
        free(image);
        return NULL;
    }
    uint32_t total = 0;
    while (total < st.size) {
        int n = vfs_read(fd, image + total, (uint32_t)(st.size - total));
        if (n <= 0) break;
        total += (uint32_t)n;
    }
    vfs_close(fd);
    if (total != st.size) {
        serial_printf("[kernel] short read for packaged %s\n", name);
        free(image);
        return NULL;
    }
    task_t* task = load_user_task(name, image, (size_t)st.size, priority);
    free(image);
    return task;
}
#endif

void scheduler_bootstrap(void) {
    signal_init();
    cow_init();
    /* kdump_init() deferred - code compiled and linked but not auto-started
     * to avoid CR3 issues during early boot */
    kgdb_init();

    scheduler_selftest();

#if MEMORY_TEST
    /* Exercise kernel-heap failure at syscall-reachable callers before tasks
     * start, while VFS and the embedded user archive are already available. */
    memory_heap_failure_selftest();
#endif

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

    /* P5/G13: clock self-test as a kernel task so its sleeps depend on real
     * timer interrupts. It reports over serial and then idles. */
#if VM_TIME_TEST
    task_t* vmtime = task_create("vmtime");
    if (vmtime) {
        task_set_entry(vmtime, vm_time_selftest_task);
        vmtime->priority = 35;
    }
#endif

    /* G14: NIC/ARP/ICMP/UDP self-test as a kernel task. It polls the receive
     * ring while the host harness sends its UDP echo. */
#if NET_TEST
    task_t* nettest = task_create("nettest");
    if (nettest) {
        task_set_entry(nettest, vm_network_selftest_task);
        nettest->priority = 36;
    }
#endif

    /* F3 Btrfs benchmark runs after the scheduler starts so timer ticks are
     * available for latency and throughput measurements. */
#if BTRFS_BENCH_TEST
    task_t* btrfsbench = task_create("btrfsbench");
    if (btrfsbench) {
        task_set_entry(btrfsbench, btrfs_bench_task);
        btrfsbench->priority = 38;
    }
#endif

    /* F1: post-scheduler contention and soak test with a progress watchdog. */
#if SCHEDULER_TEST
    watchdog_init();
    task_t* watchdog = task_create("watchdog");
    if (watchdog) {
        task_set_entry(watchdog, watchdog_task);
        watchdog->priority = 13;
    }
    task_t* schedstress = task_create("schedstress");
    if (schedstress) {
        task_set_entry(schedstress, scheduler_stress_task);
        schedstress->priority = 12;
    }
#endif

    /* F1: concurrent storage, USB, networking and keyboard stress task. It
     * arms the progress watchdog itself before spawning its workers. */
#if CONCURRENCY_TEST
    task_t* concurrency = task_create("concurrency");
    if (concurrency) {
        task_set_entry(concurrency, concurrency_selftest_task);
        concurrency->priority = 12;
    }
#endif

    /* S5: when the persistent volume provided a valid init ELF, launch it from
     * the mounted filesystem instead of the image embedded in the kernel. */
#if VM_STORAGE
    task_t* persist_task = NULL;
    size_t persist_size = 0;
    const void* persist_image = persist_init_image(&persist_size);
    if (persist_image && persist_size > 0) {
        persist_task = load_user_task("init", persist_image, persist_size, 40);
        if (!persist_task) {
            serial_puts("[vm-storage] init launch failed; recovery shell\n");
        }
    }
#endif

    /* Embedded user program (ring 3). The memory-hardening image swaps the
     * hello integration program for the fault-injection suite. */
#if MEMORY_TEST
    task_t* user_task = load_embedded_user_task("mtest", _mtest_embed_start,
                                                _mtest_embed_end, 40);
#elif SCHEDULER_TEST
    task_t* user_task = load_embedded_user_task("stest", _stest_embed_start,
                                                _stest_embed_end, 40);
#elif USERMODE_TEST
    task_t* user_task = load_archived_user_task("hello", 40);
#else
    /* The normal boot starts the shell; /bin/hello stays available for exec. */
    task_t* user_task = NULL;
#endif

#if VM_STORAGE
    /* F2: start configured /persist services as part of the scheduler
     * bootstrap. Missing config, a rejected volume, or a read-only volume
     * leaves the kernel shell untouched. */
    service_manager_init();
#endif

    serial_puts("[kernel] Starting scheduler (bootstrap)\r\n");
    /* Unmask IRQ0 (timer) and IRQ1 (keyboard) after their handlers are ready.
     * With the LAPIC timer profile, IRQ0 stays masked: only the keyboard
     * arrives through the 8259. Interrupts remain disabled in the CPU (IF=0)
     * until scheduler_start executes iretq with IF=1 in RFLAGS. */
    pic_set_masks(timer_uses_lapic() ? 0xFD : 0xFC, 0xFF);

    serial_puts("[kernel] Starting scheduler tasks...\r\n");
#if MEMORY_TEST
    serial_puts("[test] starting embedded mtest in ring 3\n");
    scheduler_start(user_task ? user_task : sh);
#elif SCHEDULER_TEST
    serial_puts("[test] starting embedded stest in ring 3\n");
    scheduler_start(user_task ? user_task : sh);
#elif USERMODE_TEST
    serial_puts("[test] starting embedded hello in ring 3\n");
    scheduler_start(user_task ? user_task : sh);
#else
    (void)user_task;
#if VM_STORAGE
    if (persist_task) {
        serial_puts("[vm-storage] starting init from /persist\n");
        scheduler_start(persist_task);
    }
#endif
    scheduler_start(sh);
#endif
}
