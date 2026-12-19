#include <mm/vmm.h>
#include <mm/paging.h>
#include <mm/heap.h>
#include <mm/oom_handler.h>
#include <mm/cow.h>
#include <panic.h>
#include <drivers/serial.h>
#include <task/task.h>
#include <task/signal.h>
#include <arch/x86_64/syscall.h>
#include <arch/x86_64/cpuid.h>
#include <arch/x86_64/msr.h>
#include <lib/string.h>

static page_table_t* kernel_page_table = NULL;
static page_table_t kernel_page_table_storage;
static page_table_t current_page_table_storage;

/* Small helper to print 64-bit hex via serial without relying on printf */
static void serial_puthex64(uint64_t v) {
    char buf[19];
    const char *hex = "0123456789ABCDEF";
    buf[0] = '0'; buf[1] = 'x';
    for (int i = 0; i < 16; ++i) {
        buf[17 - i] = hex[v & 0xF];
        v >>= 4;
    }
    buf[18] = '\0';
    serial_puts(buf);
}

void vmm_init(void) {
    /* Establish the controlled-OOM watermark before demand paging can run. */
    oom_init();
    
    /* Get current page table (set up by bootloader) */
    uint64_t cr3;
    __asm__ __volatile__("mov %%cr3, %0" : "=r"(cr3));
    
    /* Use static storage for the kernel page table wrapper to avoid using
     * malloc during early initialization.
     */
    kernel_page_table = &kernel_page_table_storage;
    kernel_page_table->pml4 = (uint64_t*)(cr3 + KERNEL_BASE);
    current_page_table_storage.pml4 = kernel_page_table->pml4;
    
    /* Enable NX (No-Execute) if supported: set EFER.NXE */
    uint64_t efer_low, efer_high;
    uint64_t efer;
    __asm__ __volatile__("rdmsr" : "=a"(efer_low), "=d"(efer_high) : "c"(MSR_EFER));
    efer = (efer_high << 32) | efer_low;
    if ((efer & EFER_NXE) == 0) {
        efer |= EFER_NXE;
        __asm__ __volatile__("wrmsr" : : "c"(MSR_EFER), "a"((uint32_t)efer), "d"((uint32_t)(efer >> 32)));
        serial_puts("[vmm] Enabled EFER.NXE for DEP\n");
    }

    /* Supervisor execution/access prevention audit:
     * - SMEP is safe to enable because no kernel path intentionally executes
     *   from a user page and all user mappings are below the kernel half.
     * - SMAP is not enabled yet: syscall and VFS paths dereference validated
     *   user pointers directly instead of going through copy_from_user-style
     *   helpers with STAC/CLAC. Enabling SMAP now would fault on every user
     *   buffer access. Keep it as an explicit K0 decision for the user-copy
     *   layer rather than a silent omission.
     * - User mappings follow W^X: writable mappings are NX, and W+X requests
     *   are rejected by mmap/mprotect and the ELF loader. The kernel's
     *   bootloader direct map is still RWX; see the status matrix note. */
    {
        cpuid_regs_t regs;
        cpuid(0, &regs);
        uint32_t max_leaf = regs.eax;
        int smep_supported = 0;
        int smap_supported = 0;
        if (max_leaf >= 7) {
            cpuid_ex(7, 0, &regs);
            smep_supported = (regs.ebx & CPUID_SMEP) != 0;
            smap_supported = (regs.ebx & CPUID_SMAP) != 0;
        }

        uint64_t cr4 = read_cr4();
        if (smep_supported) {
            write_cr4(cr4 | CR4_SMEP);
            serial_puts("[vmm] SMEP enabled\n");
        } else {
            serial_puts("[vmm] SMEP unavailable on this CPU\n");
        }
        if (smap_supported) {
            serial_puts("[vmm] SMAP deferred: user-copy stac/clac layer not implemented\n");
        } else {
            serial_puts("[vmm] SMAP unavailable on this CPU\n");
        }
    }
    serial_puts("[vmm] user W^X enforced for writable mappings\n");

    serial_puts("[vmm] Initialized virtual memory manager\n");
    /* Print configured physical bounds for sanity checks */
    serial_puts("[vmm] PHYS_MEMORY_START="); serial_puthex64(PHYS_MEMORY_START);
    serial_puts(" PHYS_MEMORY_END="); serial_puthex64(PHYS_MEMORY_END);
    serial_puts("\n");
}

/* Helper: check that a physical frame value is within expected bounds. */
static int phys_in_range(uint64_t phys) {
    if (phys >= 0x00070000ULL && phys < 0x00076000ULL) return 1;
    if (phys < PHYS_MEMORY_START) return 0;
    if (phys >= PHYS_MEMORY_END) return 0;
    return 1;
}

static int release_owned_user_page(uint64_t pte) {
    if ((pte & (PTE_PRESENT | PTE_USER | PTE_OWNED)) !=
        (PTE_PRESENT | PTE_USER | PTE_OWNED)) {
        return 0;
    }

    uint64_t page_phys = pte & 0x000FFFFFFFFFF000ULL;
    if (pte & (PTE_COW | PTE_SHARED)) {
        return cow_decref(page_phys);
    }
    return paging_free_frame(page_phys);
}

/* Safe write helper for page-table entries. Validates that when the
 * present bit is set the physical frame being written lies within the
 * expected early-boot physical memory range. This helps catch writes of
 * kernel-virtual pointers or other corrupted values into page-table slots.
 */
static void safe_write_pte(uint64_t *entry, uint64_t value, const char *tag) {
    if (value & PTE_PRESENT) {
        /* Extract physical page number (bits 12-51), clearing flags (0-11)
         * and reserved/NX bits (52-63). PAGE_NX (bit 63) must be masked out
         * so phys_in_range checks the real physical address. */
        uint64_t phys = value & 0x000FFFFFFFFFF000ULL;
        if (!phys_in_range(phys)) {
            serial_puts("[vmm] BAD PTE WRITE: "); serial_puts(tag);
            serial_puts(" val="); serial_puthex64(value);
            serial_puts(" phys="); serial_puthex64(phys);
            serial_puts("\n");
            PANIC("Invalid PTE write");
        }
    }
    *entry = value;
}

page_table_t* vmm_create_page_table(void) {
    page_table_t* pt = (page_table_t*)malloc(sizeof(page_table_t));
    if (!pt) return NULL;
    
    /* Allocate PML4 */
    uint64_t pml4_frame = paging_alloc_frame();
    if (!pml4_frame) {
        free(pt);
        return NULL;
    }
    
    pt->pml4 = (uint64_t*)(pml4_frame + KERNEL_BASE);
    memset((void*)pt->pml4, 0, 4096);
    
    /* Copy the kernel's low identity mappings into private page-table pages.
     * The kernel executes from low addresses, so these supervisor mappings
     * must remain present after switching to a user CR3. Private table pages
     * let user mappings be added without modifying the kernel's page tables. */
    if (kernel_page_table) {
        for (int pml4_idx = 0; pml4_idx < 256; pml4_idx++) {
            uint64_t pml4e = kernel_page_table->pml4[pml4_idx];
            if (!(pml4e & PTE_PRESENT)) continue;

            uint64_t new_pdpt_frame = paging_alloc_frame();
            if (!new_pdpt_frame) {
                vmm_destroy_page_table(pt);
                return NULL;
            }
            memset((void*)(new_pdpt_frame + KERNEL_BASE), 0, 4096);
            uint64_t* src_pdpt = (uint64_t*)((pml4e & ~0xFFFULL) + KERNEL_BASE);
            uint64_t* dst_pdpt = (uint64_t*)(new_pdpt_frame + KERNEL_BASE);
            safe_write_pte(&pt->pml4[pml4_idx],
                           new_pdpt_frame |
                               (pml4e & ~0x000FFFFFFFFFF000ULL & ~PTE_USER),
                           "create:copy_low_pml4");

            for (int pdpt_idx = 0; pdpt_idx < 512; pdpt_idx++) {
                uint64_t pdpte = src_pdpt[pdpt_idx];
                if (!(pdpte & PTE_PRESENT)) continue;
                if (pdpte & PTE_PS) {
                    if (!(pdpte & PTE_USER)) dst_pdpt[pdpt_idx] = pdpte;
                    continue;
                }

                uint64_t new_pd_frame = paging_alloc_frame();
                if (!new_pd_frame) {
                    vmm_destroy_page_table(pt);
                    return NULL;
                }
                memset((void*)(new_pd_frame + KERNEL_BASE), 0, 4096);
                uint64_t* src_pd = (uint64_t*)((pdpte & ~0xFFFULL) + KERNEL_BASE);
                uint64_t* dst_pd = (uint64_t*)(new_pd_frame + KERNEL_BASE);
                safe_write_pte(&dst_pdpt[pdpt_idx],
                               new_pd_frame |
                                   (pdpte & ~0x000FFFFFFFFFF000ULL & ~PTE_USER),
                               "create:copy_low_pdpt");

                for (int pd_idx = 0; pd_idx < 512; pd_idx++) {
                    uint64_t pde = src_pd[pd_idx];
                    if (!(pde & PTE_PRESENT)) continue;
                    if (pde & PTE_PS) {
                        if (!(pde & PTE_USER)) dst_pd[pd_idx] = pde;
                        continue;
                    }

                    uint64_t new_pt_frame = paging_alloc_frame();
                    if (!new_pt_frame) {
                        vmm_destroy_page_table(pt);
                        return NULL;
                    }
                    uint64_t* src_pt = (uint64_t*)((pde & ~0xFFFULL) + KERNEL_BASE);
                    uint64_t* dst_pt = (uint64_t*)(new_pt_frame + KERNEL_BASE);
                    for (int pt_idx = 0; pt_idx < 512; pt_idx++) {
                        uint64_t pte = src_pt[pt_idx];
                        if ((pte & (PTE_PRESENT | PTE_USER)) == PTE_PRESENT) {
                            dst_pt[pt_idx] = pte;
                        }
                    }
                    safe_write_pte(&dst_pd[pd_idx],
                                   new_pt_frame |
                                       (pde & ~0x000FFFFFFFFFF000ULL & ~PTE_USER),
                                   "create:copy_low_pd");
                }
            }
        }
    }

    /* Upper-half kernel mappings are shared and supervisor-only. */
    if (kernel_page_table) {
        for (int i = 256; i < 512; i++) {
            safe_write_pte(&pt->pml4[i], kernel_page_table->pml4[i], "create:copy_kernel_pml4");
        }
    }
    
    return pt;
}

void vmm_destroy_page_table(page_table_t* pt) {
    if (!pt || !pt->pml4) return;
    
    /* Free user-space page tables (lower half only) */
    for (int pml4_idx = 0; pml4_idx < 256; pml4_idx++) {
        if (!(pt->pml4[pml4_idx] & PTE_PRESENT)) continue;

        uint64_t pdpt_phys = pt->pml4[pml4_idx] & ~0xFFF;
        uint64_t* pdpt = (uint64_t*)(pdpt_phys + KERNEL_BASE);
        for (int pdpt_idx = 0; pdpt_idx < 512; pdpt_idx++) {
            if (!(pdpt[pdpt_idx] & PTE_PRESENT)) continue;
            if (pdpt[pdpt_idx] & PTE_PS) continue;

            uint64_t pd_phys = pdpt[pdpt_idx] & ~0xFFF;
            uint64_t* pd = (uint64_t*)(pd_phys + KERNEL_BASE);
            for (int pd_idx = 0; pd_idx < 512; pd_idx++) {
                if (!(pd[pd_idx] & PTE_PRESENT)) continue;
                if (pd[pd_idx] & PTE_PS) continue;

                uint64_t pt_phys = pd[pd_idx] & ~0xFFF;
                uint64_t* pt_table = (uint64_t*)(pt_phys + KERNEL_BASE);
                for (int pt_idx = 0; pt_idx < 512; pt_idx++) {
                    uint64_t pte = pt_table[pt_idx];
                    if (release_owned_user_page(pte) != 0) {
                        serial_puts("[vmm] Failed to release owned user frame during teardown\n");
                    }
                }
                if (paging_free_frame(pt_phys) != 0) {
                    serial_puts("[vmm] Failed to release page-table frame during teardown\n");
                }
            }
            if (paging_free_frame(pd_phys) != 0) {
                serial_puts("[vmm] Failed to release page-directory frame during teardown\n");
            }
        }
        if (paging_free_frame(pdpt_phys) != 0) {
            serial_puts("[vmm] Failed to release PDPT frame during teardown\n");
        }
    }

    /* Free the PML4 frame itself (pt->pml4 is a kernel-virtual pointer) */
    {
        uint64_t pml4_phys = (uint64_t)pt->pml4 - KERNEL_BASE;
        if (paging_free_frame(pml4_phys) != 0) {
            serial_puts("[vmm] Failed to release PML4 frame during teardown\n");
        }
    }
    free(pt);
}

static int vmm_map_page_flags(page_table_t* pt, uint64_t vaddr, uint64_t paddr,
                              uint64_t flags, int owned) {
    if (!pt || !pt->pml4 || (vaddr & 0xFFFULL) != 0 ||
        (paddr & 0xFFFULL) != 0 || !phys_in_range(paddr) ||
        ((vaddr >> 47) != 0 && (vaddr >> 47) != 0x1FFFF) ||
        ((flags & PTE_USER) && vaddr >= 0x0000800000000000ULL)) {
        return -1;
    }
    if (flags & PTE_USER) {
        if (owned) flags |= PTE_OWNED;
        else flags &= ~PTE_OWNED;
    }
    VMM_DEBUG_BLOCK(serial_puts("[vmm_map_page] vaddr="); serial_puthex64(vaddr););
    VMM_DEBUG_BLOCK(serial_puts(" paddr="); serial_puthex64(paddr); serial_puts("\n"););
    
    /* Extract indices */
    uint64_t pml4_idx = (vaddr >> 39) & 0x1FF;
    uint64_t pdpt_idx = (vaddr >> 30) & 0x1FF;
    uint64_t pd_idx   = (vaddr >> 21) & 0x1FF;
    uint64_t pt_idx   = (vaddr >> 12) & 0x1FF;
    
    /* Get or create PDPT */
    uint64_t* pdpt;
    uint64_t new_pdpt_frame = 0;
    uint64_t new_pd_frame = 0;
    VMM_DEBUG_BLOCK(serial_puts("[vmm_map_page] pml4["); serial_puthex64(pml4_idx); serial_puts("] = "); serial_puthex64(pt->pml4[pml4_idx]); serial_puts("\n"););
    if (!(pt->pml4[pml4_idx] & PTE_PRESENT)) {
        uint64_t frame = paging_alloc_frame();
        VMM_DEBUG_BLOCK(serial_puts("[vmm_map_page] alloc frame for PDPT -> phys="); serial_puthex64(frame); serial_puts("\n"););
        if (!frame) return -1;
        new_pdpt_frame = frame;
        /* Clear the newly allocated frame via kernel virtual mapping */
        memset((void*)(frame + KERNEL_BASE), 0, 4096);
        safe_write_pte(&pt->pml4[pml4_idx], frame | PTE_PRESENT | PTE_WRITE | (flags & PTE_USER), "map:alloc_pdpt");
    }
    {
        uint64_t pml4_phys = pt->pml4[pml4_idx] & ~0xFFF;
        if (!phys_in_range(pml4_phys)) {
            serial_puts("[vmm] SANITY FAIL: pml4 entry physical out-of-range: "); serial_puthex64(pml4_phys); serial_puts("\n");
            PANIC("pml4 entry physical out-of-range");
        }
        pdpt = (uint64_t*)(pml4_phys + KERNEL_BASE);
    }
    VMM_DEBUG_BLOCK(serial_puts("[vmm_map_page] pdpt entry = "); serial_puthex64(pdpt[pdpt_idx]); serial_puts("\n"););
    
    /* Get or create PD */
    uint64_t* pd;
    if (!(pdpt[pdpt_idx] & PTE_PRESENT)) {
        uint64_t frame = paging_alloc_frame();
        VMM_DEBUG_BLOCK(serial_puts("[vmm_map_page] alloc frame for PD -> phys="); serial_puthex64(frame); serial_puts("\n"););
        if (!frame) {
            if (new_pdpt_frame) {
                pt->pml4[pml4_idx] = 0;
                if (paging_free_frame(new_pdpt_frame) != 0) {
                    serial_puts("[vmm] Failed to release PDPT after map failure\n");
                }
            }
            return -1;
        }
        new_pd_frame = frame;
        memset((void*)(frame + KERNEL_BASE), 0, 4096);
        safe_write_pte(&pdpt[pdpt_idx], frame | PTE_PRESENT | PTE_WRITE | (flags & PTE_USER), "map:alloc_pd");
    }
    {
        uint64_t pd_phys = pdpt[pdpt_idx] & ~0xFFF;
        if (!phys_in_range(pd_phys)) {
            serial_puts("[vmm] SANITY FAIL: pdpt entry physical out-of-range: "); serial_puthex64(pd_phys); serial_puts("\n");
            PANIC("pdpt entry physical out-of-range");
        }
        pd = (uint64_t*)(pd_phys + KERNEL_BASE);
    }
    VMM_DEBUG_BLOCK(serial_puts("[vmm_map_page] pd entry = "); serial_puthex64(pd[pd_idx]); serial_puts("\n"););
    
    /* Propagate PTE_USER up through all page-table levels so the CPU's
     * user-mode page-table walk succeeds at every level. The kernel page table
     * has supervisor-only upper-level entries; user mappings need US=1 on
     * PML4, PDPT, and PD entries or the CPU faults before reaching the PTE. */
    if (flags & PTE_USER) {
        pt->pml4[pml4_idx] |= PTE_USER;
        pdpt[pdpt_idx] |= PTE_USER;
        if (!(pd[pd_idx] & PTE_PS)) {
            pd[pd_idx] |= PTE_USER;
        }
    }
    
    /* Get or create PT */
    uint64_t* pt_table;
    if (!(pd[pd_idx] & PTE_PRESENT)) {
        uint64_t frame = paging_alloc_frame();
        VMM_DEBUG_BLOCK(serial_puts("[vmm_map_page] alloc frame for PT -> phys="); serial_puthex64(frame); serial_puts("\n"););
        if (!frame) {
            if (new_pd_frame) {
                pdpt[pdpt_idx] = 0;
                if (paging_free_frame(new_pd_frame) != 0) {
                    serial_puts("[vmm] Failed to release PD after map failure\n");
                }
            }
            if (new_pdpt_frame) {
                pt->pml4[pml4_idx] = 0;
                if (paging_free_frame(new_pdpt_frame) != 0) {
                    serial_puts("[vmm] Failed to release PDPT after map failure\n");
                }
            }
            return -1;
        }
        memset((void*)(frame + KERNEL_BASE), 0, 4096);
        safe_write_pte(&pd[pd_idx], frame | PTE_PRESENT | PTE_WRITE | (flags & PTE_USER), "map:alloc_pt");
        pt_table = (uint64_t*)(frame + KERNEL_BASE);
    } else if (pd[pd_idx] & PTE_PS) {
        /* PD entry is a 2MB huge page (PS bit set). Split into 4KB pages so
         * we can map individual pages with per-page flags (e.g., PTE_USER).
         * The bootloader may identity-map low addresses as huge pages without
         * PTE_USER. */
        if (vmm_split_huge_page(pt, vaddr) != 0) return -1;
        if (flags & PTE_USER) pd[pd_idx] |= PTE_USER;
        /* Now pd[pd_idx] points to a regular PT page */
        uint64_t pt_phys = pd[pd_idx] & ~0xFFF;
        pt_table = (uint64_t*)(pt_phys + KERNEL_BASE);
    } else {
        uint64_t pt_phys = pd[pd_idx] & ~0xFFF;
        if (!phys_in_range(pt_phys)) {
            serial_puts("[vmm] SANITY FAIL: pd entry physical out-of-range: "); serial_puthex64(pt_phys); serial_puts("\n");
            PANIC("pd entry physical out-of-range");
        }
        pt_table = (uint64_t*)(pt_phys + KERNEL_BASE);
    }
    VMM_DEBUG_BLOCK(serial_puts("[vmm_map_page] pt_table["); serial_puthex64(pt_idx); serial_puts("] existing = "); serial_puthex64(pt_table[pt_idx]); serial_puts("\n"););
    
    /* Map page */
    safe_write_pte(&pt_table[pt_idx], (paddr & ~0xFFF) | flags, "map:map_page");
    VMM_DEBUG_BLOCK(serial_puts("[vmm_map_page] wrote pt_table["); serial_puthex64(pt_idx); serial_puts("] = "); serial_puthex64(pt_table[pt_idx]); serial_puts("\n"););
    
    /* Flush TLB for this address */
    __asm__ __volatile__("invlpg (%0)" : : "r"(vaddr) : "memory");
    
    return 0;
}

int vmm_map_page(page_table_t* pt, uint64_t vaddr, uint64_t paddr,
                 uint64_t flags) {
    return vmm_map_page_flags(pt, vaddr, paddr, flags, 1);
}

int vmm_map_shared_page(page_table_t* pt, uint64_t vaddr, uint64_t paddr,
                        uint64_t flags) {
    /* Mark the leaf so fork and CoW can identify a shared file alias from the
     * page table alone, without consulting the mmap registry. */
    return vmm_map_page_flags(pt, vaddr, paddr, flags | PTE_FILE, 0);
}

void vmm_unmap_page(page_table_t* pt, uint64_t vaddr) {
    if (!pt) return;
    
    uint64_t pml4_idx = (vaddr >> 39) & 0x1FF;
    uint64_t pdpt_idx = (vaddr >> 30) & 0x1FF;
    uint64_t pd_idx   = (vaddr >> 21) & 0x1FF;
    uint64_t pt_idx   = (vaddr >> 12) & 0x1FF;
    
    if (!(pt->pml4[pml4_idx] & PTE_PRESENT)) return;
    uint64_t pdpt_phys = pt->pml4[pml4_idx] & ~0xFFF;
    uint64_t* pdpt = (uint64_t*)(pdpt_phys + KERNEL_BASE);

    if (!(pdpt[pdpt_idx] & PTE_PRESENT)) return;
    uint64_t pd_phys = pdpt[pdpt_idx] & ~0xFFF;
    uint64_t* pd = (uint64_t*)(pd_phys + KERNEL_BASE);

    if (!(pd[pd_idx] & PTE_PRESENT)) return;
    if (pd[pd_idx] & PTE_PS) return;
    uint64_t pt_phys = pd[pd_idx] & ~0xFFF;
    uint64_t* pt_table = (uint64_t*)(pt_phys + KERNEL_BASE);

    uint64_t old_pte = pt_table[pt_idx];
    if (release_owned_user_page(old_pte) != 0) {
        serial_puts("[vmm] Failed to release owned user frame during unmap\n");
    }
    safe_write_pte(&pt_table[pt_idx], 0, "unmap:pt_clear");
    __asm__ __volatile__("invlpg (%0)" : : "r"(vaddr) : "memory");
}

uint64_t vmm_get_physical(page_table_t* pt, uint64_t vaddr) {
    if (!pt) return 0;
    
    uint64_t pml4_idx = (vaddr >> 39) & 0x1FF;
    uint64_t pdpt_idx = (vaddr >> 30) & 0x1FF;
    uint64_t pd_idx   = (vaddr >> 21) & 0x1FF;
    uint64_t pt_idx   = (vaddr >> 12) & 0x1FF;
    
    if (!(pt->pml4[pml4_idx] & PTE_PRESENT)) return 0;
    uint64_t pdpt_phys = pt->pml4[pml4_idx] & ~0xFFF;
    uint64_t* pdpt = (uint64_t*)(pdpt_phys + KERNEL_BASE);

    if (!(pdpt[pdpt_idx] & PTE_PRESENT)) return 0;
    if (pdpt[pdpt_idx] & PTE_PS) {
        return (pdpt[pdpt_idx] & 0x000FFFFFC0000000ULL) |
               (vaddr & 0x3FFFFFFFULL);
    }
    uint64_t pd_phys = pdpt[pdpt_idx] & ~0xFFF;
    uint64_t* pd = (uint64_t*)(pd_phys + KERNEL_BASE);

    if (!(pd[pd_idx] & PTE_PRESENT)) return 0;
    if (pd[pd_idx] & PTE_PS) {
        return (pd[pd_idx] & 0x000FFFFFFFE00000ULL) |
               (vaddr & 0x1FFFFFULL);
    }
    uint64_t pt_phys = pd[pd_idx] & ~0xFFF;
    uint64_t* pt_table = (uint64_t*)(pt_phys + KERNEL_BASE);
    
    if (!(pt_table[pt_idx] & PTE_PRESENT)) return 0;
    
    return (pt_table[pt_idx] & 0x000FFFFFFFFFF000ULL) | (vaddr & 0xFFF);
}

int vmm_is_user_accessible(page_table_t* pt, uint64_t vaddr) {
    if (!pt || !pt->pml4) return 0;
    if (vaddr >= 0x0000800000000000ULL) return 0;

    uint64_t pml4_idx = (vaddr >> 39) & 0x1FF;
    uint64_t pdpt_idx = (vaddr >> 30) & 0x1FF;
    uint64_t pd_idx = (vaddr >> 21) & 0x1FF;
    uint64_t pt_idx = (vaddr >> 12) & 0x1FF;

    uint64_t pml4e = pt->pml4[pml4_idx];
    if (!(pml4e & PTE_PRESENT) || !(pml4e & PTE_USER)) return 0;
    uint64_t* pdpt = (uint64_t*)((pml4e & 0x000FFFFFFFFFF000ULL) + KERNEL_BASE);

    uint64_t pdpte = pdpt[pdpt_idx];
    if (!(pdpte & PTE_PRESENT) || !(pdpte & PTE_USER)) return 0;
    if (pdpte & PTE_PS) return 1;
    uint64_t* pd = (uint64_t*)((pdpte & 0x000FFFFFFFFFF000ULL) + KERNEL_BASE);

    uint64_t pde = pd[pd_idx];
    if (!(pde & PTE_PRESENT) || !(pde & PTE_USER)) return 0;
    if (pde & PTE_PS) return 1;
    uint64_t* pt_table = (uint64_t*)((pde & 0x000FFFFFFFFFF000ULL) + KERNEL_BASE);

    uint64_t pte = pt_table[pt_idx];
    return (pte & (PTE_PRESENT | PTE_USER)) == (PTE_PRESENT | PTE_USER);
}

static uint64_t* vmm_user_leaf_entry(page_table_t* pt, uint64_t vaddr,
                                     int require_write) {
    if (!pt || !pt->pml4 || vaddr >= 0x0000800000000000ULL) return NULL;
    uint64_t pml4e = pt->pml4[(vaddr >> 39) & 0x1FF];
    uint64_t required = PTE_PRESENT | PTE_USER | (require_write ? PTE_WRITE : 0);
    if ((pml4e & required) != required) return NULL;
    uint64_t* pdpt = (uint64_t*)((pml4e & 0x000FFFFFFFFFF000ULL) + KERNEL_BASE);
    uint64_t pdpte = pdpt[(vaddr >> 30) & 0x1FF];
    if ((pdpte & required) != required || (pdpte & PTE_PS)) return NULL;
    uint64_t* pd = (uint64_t*)((pdpte & 0x000FFFFFFFFFF000ULL) + KERNEL_BASE);
    uint64_t pde = pd[(vaddr >> 21) & 0x1FF];
    if ((pde & required) != required || (pde & PTE_PS)) return NULL;
    uint64_t* table = (uint64_t*)((pde & 0x000FFFFFFFFFF000ULL) + KERNEL_BASE);
    uint64_t* leaf = &table[(vaddr >> 12) & 0x1FF];
    if ((*leaf & (PTE_PRESENT | PTE_USER)) != (PTE_PRESENT | PTE_USER)) return NULL;
    return leaf;
}

int vmm_prepare_user_write(page_table_t* pt, uint64_t addr, uint64_t len) {
    if (len == 0) return 0;
    if (!pt || addr >= 0x0000800000000000ULL ||
        len > 0x0000800000000000ULL - addr) return -1;

    page_table_t* current = vmm_get_current_page_table();
    if (!current || current->pml4 != pt->pml4) return -1;

    uint64_t page = addr & ~0xFFFULL;
    uint64_t last = (addr + len - 1) & ~0xFFFULL;
    for (;;) {
        uint64_t* leaf = vmm_user_leaf_entry(pt, page, 1);
        if (!leaf) return -1;
        if (!(*leaf & PTE_WRITE)) {
            if (!(*leaf & PTE_COW) || cow_handle_fault(page) != 0) return -1;
            leaf = vmm_user_leaf_entry(pt, page, 1);
            if (!leaf || !(*leaf & PTE_WRITE)) return -1;
        }
        if (page == last) break;
        page += 0x1000ULL;
    }
    return 0;
}

int vmm_protect_user_page(page_table_t* pt, uint64_t vaddr, uint64_t flags) {
    if (!pt || (vaddr & 0xFFFULL)) return -1;
    page_table_t* current = vmm_get_current_page_table();
    if (!current || current->pml4 != pt->pml4) return -1;

    uint64_t* leaf = vmm_user_leaf_entry(pt, vaddr, 0);
    if (!leaf) return -1;
    uint64_t updated = *leaf & ~(PTE_WRITE | PAGE_NX);
    updated |= flags & (PTE_WRITE | PAGE_NX);
    if (*leaf & PTE_COW) {
        updated &= ~PTE_WRITE;
    } else if ((*leaf & PTE_SHARED) && (flags & PTE_WRITE)) {
        updated = (updated & ~PTE_SHARED) | PTE_COW;
        updated &= ~PTE_WRITE;
    }
    *leaf = updated;
    __asm__ __volatile__("invlpg (%0)" : : "r"(vaddr) : "memory");
    return 0;
}

/* Split a 2MB huge page at vaddr into 512 4KB pages in the given page table.
 * The bootloader may identity-map low addresses as huge pages without
 * PTE_USER, which blocks user-mode access after iretq to ring 3.
 * Returns 0 on success, -1 on failure. */
int vmm_split_huge_page(page_table_t* pt, uint64_t vaddr) {
    if (!pt) return -1;

    uint64_t pml4_idx = (vaddr >> 39) & 0x1FF;
    uint64_t pdpt_idx = (vaddr >> 30) & 0x1FF;
    uint64_t pd_idx   = (vaddr >> 21) & 0x1FF;

    if (!(pt->pml4[pml4_idx] & PTE_PRESENT)) return -1;
    uint64_t pdpt_phys = pt->pml4[pml4_idx] & ~0xFFF;
    if (!phys_in_range(pdpt_phys)) {
        serial_puts("[vmm_split_huge_page] BAD pdpt phys\n");
        return -1;
    }
    uint64_t* pdpt = (uint64_t*)(pdpt_phys + KERNEL_BASE);
    if (!(pdpt[pdpt_idx] & PTE_PRESENT)) return -1;
    uint64_t pd_phys = pdpt[pdpt_idx] & ~0xFFF;
    if (!phys_in_range(pd_phys)) {
        serial_puts("[vmm_split_huge_page] BAD pd phys\n");
        return -1;
    }
    uint64_t* pd = (uint64_t*)(pd_phys + KERNEL_BASE);

    if (!(pd[pd_idx] & PTE_PRESENT)) return -1;

    /* Not a huge page, nothing to split */
    if (!(pd[pd_idx] & PTE_PS)) return 0;

    uint64_t huge_entry = pd[pd_idx];
    uint64_t huge_phys = huge_entry & 0x000FFFFFFFE00000ULL;
    uint64_t huge_flags = huge_entry & (0xFFFULL | PAGE_NX);
    huge_flags &= ~PTE_PS;

    uint64_t frame = paging_alloc_frame();
    VMM_DEBUG_BLOCK(serial_puts("[vmm_split_huge_page] vaddr="); serial_puthex64(vaddr);
        serial_puts(" huge_phys="); serial_puthex64(huge_phys); serial_puts("\n"););
    if (!frame) return -1;
    memset((void*)(frame + KERNEL_BASE), 0, 4096);

    uint64_t* pt_table = (uint64_t*)(frame + KERNEL_BASE);
    /* Map all 512 4KB pages covering the full 2MB range */
    for (int i = 0; i < 512; i++) {
        pt_table[i] = (huge_phys + (uint64_t)i * 4096) | huge_flags | PTE_PRESENT;
    }

    /* Update PDE to point to new PT, dropping the huge-page flag */
    safe_write_pte(&pd[pd_idx], frame | huge_flags | PTE_PRESENT,
                   "map:split_huge_page");
    __asm__ __volatile__("invlpg (%0)" : : "r"(vaddr) : "memory");

    return 0;
}

void vmm_switch_page_table(page_table_t* pt) {
    if (!pt) return;
    /* pt->pml4 is a kernel-virtual pointer (phys + KERNEL_BASE). CR3 expects a
     * physical address, so subtract KERNEL_BASE to obtain the frame physical.
     */
    uint64_t pml4_phys = (uint64_t)pt->pml4 - KERNEL_BASE;
    __asm__ __volatile__("mov %0, %%cr3" : : "r"(pml4_phys) : "memory");
    current_page_table_storage.pml4 = pt->pml4;
}

page_table_t* vmm_get_current_page_table(void) {
    return &current_page_table_storage;
}

page_table_t* vmm_kernel_page_table(void) {
    return kernel_page_table;
}

#define MAX_USER_STACK_SIZE (8 * 1024 * 1024)  /* 8MB max stack */

static void terminate_user_memory_fault(int signal, const char* reason) {
    task_t* task = task_current();
    if (!task || task->ring != 3) {
        PANIC("User memory fault without a current user task");
    }

    serial_puts(reason);
    /* Use the normal exit path. A shell-launched image has return_to_shell
     * set, so this releases the dead address space and resumes the kernel
     * shell instead of leaving the only task stuck in TASK_EXITING (which
     * would halt the CPU). A forked child is marked exiting and reaped by
     * its parent with exit_code = 128 + signal. */
    sys_exit(128 + signal);
    PANIC("User memory fault did not terminate the task");
}

void vmm_page_fault_handler(uint64_t error_code, uint64_t faulting_addr) {
    serial_puts("[PF] fault at ");
    for (int i = 60; i >= 0; i -= 4) {
        uint8_t nib = (uint8_t)((faulting_addr >> i) & 0xF);
        serial_putc(nib < 10 ? '0' + nib : 'a' + nib - 10);
    }
    serial_puts(" err=");
    for (int i = 3; i >= 0; i--) {
        serial_putc('0' + ((error_code >> i) & 0xF));
    }
    serial_puts("\n");
    /* Get current page table */
    uint64_t cr3;
    __asm__ __volatile__("mov %%cr3, %0" : "=r"(cr3));
    page_table_t pt_wrapper;
    /* Convert CR3 (physical PML4 frame) into the kernel virtual alias so
     * vmm_map_page and other helpers can dereference page-table entries.
     */
    pt_wrapper.pml4 = (uint64_t*)(cr3 + KERNEL_BASE);
    
    /* Debug: dump page table entries at faulting address */
    serial_puts("[PF] PTE walk: ");
    {
        uint64_t faddr = faulting_addr;
        uint64_t pml4_idx = (faddr >> 39) & 0x1FF;
        uint64_t pdpt_idx = (faddr >> 30) & 0x1FF;
        uint64_t pd_idx   = (faddr >> 21) & 0x1FF;
        uint64_t pt_idx   = (faddr >> 12) & 0x1FF;
        
        serial_puts("PML4[");
        serial_putc('0' + pml4_idx);
        serial_puts("]=");
        uint64_t pml4e = pt_wrapper.pml4[pml4_idx];
        serial_puthex64(pml4e);
        serial_puts(" ");
        if (pml4e & PTE_PRESENT) {
            uint64_t pdpt_phys = pml4e & ~0xFFF;
            uint64_t* pdpt = (uint64_t*)(pdpt_phys + KERNEL_BASE);
            serial_puts("PDPT[");
            serial_putc('0' + pdpt_idx);
            serial_puts("]=");
            uint64_t pdpte = pdpt[pdpt_idx];
            serial_puthex64(pdpte);
            serial_puts(" ");
            if (pdpte & PTE_PRESENT) {
                uint64_t pd_phys = pdpte & ~0xFFF;
                uint64_t* pd = (uint64_t*)(pd_phys + KERNEL_BASE);
                serial_puts("PD[");
                serial_putc('0' + pd_idx);
                serial_puts("]=");
                uint64_t pde = pd[pd_idx];
                serial_puthex64(pde);
                serial_puts(" ");
                if (pde & PTE_PRESENT) {
                    if (pde & PTE_PS) {
                        serial_puts("HUGEPAGE ");
                    } else {
                        uint64_t pt_phys = pde & ~0xFFF;
                        uint64_t* pt = (uint64_t*)(pt_phys + KERNEL_BASE);
                        serial_puts("PT[");
                        serial_putc('0' + pt_idx);
                        serial_puts("]=");
                        uint64_t pte = pt[pt_idx];
                        serial_puthex64(pte);
                        serial_puts(" ");
                    }
                } else {
                    serial_puts("PD-NP ");
                }
            } else {
                serial_puts("PDPT-NP ");
            }
        } else {
            serial_puts("PML4-NP ");
        }
        serial_puts("\r\n");
    }
    
    /* Demand-map user pages covered by a VMA (for example a grow-down
     * region, or a hole left after explicit region expansion). Then fall
     * through to the fixed task stack policy for addresses outside any VMA. */
    if (!(error_code & 0x1) && (error_code & 0x4) &&
        faulting_addr < 0x0000800000000000ULL) {
        task_t* task = task_current();
        uint64_t page_addr = faulting_addr & ~0xFFFULL;
        if (task && task->ring == 3 && page_addr < faulting_addr + 0x1000) {
            vma_t* vma = vma_find(&task->vmas, page_addr);
            if (!vma) {
                vma_t* grow = vma_find_growdown(&task->vmas, page_addr);
                if (grow &&
                    vma_expand_down(&task->vmas, grow, page_addr) == 0) {
                    vma = grow;
                    serial_printf("[vmm] Grow-down mapping extended to 0x%lx\n",
                                  (unsigned long)page_addr);
                }
            }
            if (vma) {
                if (((error_code & 0x2) && !(vma->prot & PROT_WRITE)) ||
                    ((error_code & 0x10) && !(vma->prot & PROT_EXEC))) {
                    terminate_user_memory_fault(SIGSEGV,
                        "[vmm] VMA permission fault\n");
                }
                if (oom_check_frames(1) != OOM_OK) {
                    terminate_user_memory_fault(SIGBUS,
                        "[vmm] System out of physical frames for VMA page\n");
                }
                uint64_t paddr = paging_alloc_frame();
                if (!paddr) {
                    terminate_user_memory_fault(SIGBUS,
                        "[vmm] VMA page allocation exhausted memory\n");
                }
                uint64_t flags = PTE_PRESENT | PTE_USER;
                if (vma->prot & PROT_WRITE) flags |= PTE_WRITE;
                if (!(vma->prot & PROT_EXEC)) flags |= PAGE_NX;
                if (vmm_map_page(&pt_wrapper, page_addr, paddr, flags) != 0) {
                    if (paging_free_frame(paddr) != 0) {
                        serial_puts("[vmm] Failed to release frame after VMA map failure\n");
                    }
                    terminate_user_memory_fault(SIGBUS,
                        "[vmm] Failed to map VMA page\n");
                }
                memset((void*)page_addr, 0, 4096);
                return;
            }
        }
    }

    /* Demand-map only user stack pages inside the task's declared stack range.
     * Arbitrary absent user addresses are faults, not implicit mappings. */
    if (!(error_code & 0x1) && (error_code & 0x4) &&
        faulting_addr < 0x0000800000000000ULL) {
        task_t* task = task_current();
        uint64_t page_addr = faulting_addr & ~0xFFFULL;
        if (!task || task->ring != 3 || !task->user_stack_top ||
            task->user_stack_top < MAX_USER_STACK_SIZE ||
            task->user_stack_base > task->user_stack_top) {
            terminate_user_memory_fault(SIGSEGV, "[vmm] Invalid user page fault\n");
        }

        uint64_t stack_top = task->user_stack_top;
        uint64_t stack_limit = stack_top - MAX_USER_STACK_SIZE;
        uint64_t stack_base = task->user_stack_base;
        if (page_addr < stack_limit || page_addr >= stack_top ||
            page_addr >= stack_base) {
            terminate_user_memory_fault(SIGSEGV, "[vmm] User fault outside stack region\n");
        }
        if (page_addr == stack_limit) {
            terminate_user_memory_fault(SIGSEGV, "[vmm] User stack guard page hit\n");
        }

        if (oom_check_frames(1) != OOM_OK) {
            terminate_user_memory_fault(SIGBUS,
                "[vmm] System out of physical frames for stack page\n");
        }
        uint64_t paddr = paging_alloc_frame();
        if (!paddr) {
            terminate_user_memory_fault(SIGBUS, "[vmm] User stack allocation exhausted memory\n");
        }

        uint64_t flags = PTE_PRESENT | PTE_USER | PTE_WRITE | PAGE_NX;
        if (vmm_map_page(&pt_wrapper, page_addr, paddr, flags) != 0) {
            if (paging_free_frame(paddr) != 0) {
                serial_puts("[vmm] Failed to release frame after stack-map failure\n");
            }
            terminate_user_memory_fault(SIGBUS, "[vmm] Failed to map user stack page\n");
        }

        memset((void*)page_addr, 0, 4096);
        task->user_stack_base = page_addr;
        serial_puts("[vmm] Demand-paged user stack page\n");
        return;
    }
    
    /* Check for Copy-on-Write fault: present page, write access, PTE_COW set */
    if ((error_code & 0x1) && (error_code & 0x2) && (error_code & 0x4) &&
        faulting_addr < 0x0000800000000000ULL) {  /* User space */
        uint64_t cw_pml4_idx = (faulting_addr >> 39) & 0x1FF;
        uint64_t cw_pdpt_idx = (faulting_addr >> 30) & 0x1FF;
        uint64_t cw_pd_idx   = (faulting_addr >> 21) & 0x1FF;
        uint64_t cw_pt_idx   = (faulting_addr >> 12) & 0x1FF;

        uint64_t cw_pml4e = pt_wrapper.pml4[cw_pml4_idx];
        if (cw_pml4e & PTE_PRESENT) {
            uint64_t* cw_pdpt = (uint64_t*)((cw_pml4e & ~0xFFF) + KERNEL_BASE);
            uint64_t cw_pdpte = cw_pdpt[cw_pdpt_idx];
            if ((cw_pdpte & PTE_PRESENT) && !(cw_pdpte & PTE_PS)) {
                uint64_t* cw_pd = (uint64_t*)((cw_pdpte & ~0xFFF) + KERNEL_BASE);
                uint64_t cw_pde = cw_pd[cw_pd_idx];
                if ((cw_pde & PTE_PRESENT) && !(cw_pde & PTE_PS)) {
                    uint64_t* cw_pt = (uint64_t*)((cw_pde & ~0xFFF) + KERNEL_BASE);
                    uint64_t cw_pte = cw_pt[cw_pt_idx];
                    if ((cw_pte & PTE_PRESENT) && (cw_pte & PTE_COW)) {
                        /* CoW fault - copy the page */
                        if (oom_check_frames(1) != OOM_OK) {
                            terminate_user_memory_fault(SIGBUS,
                                "[vmm] CoW failed: system out of frames\n");
                        }
                        if (cow_handle_fault(faulting_addr) != 0) {
                            terminate_user_memory_fault(SIGBUS,
                                "[vmm] CoW allocation failed\n");
                        }
                        serial_printf("[vmm] CoW fault handled at 0x%x\n", faulting_addr);
                        return; /* Success - return to user code */
                    }
                }
            }
        }
    }

    /* Invalid page fault - send SIGSEGV/SIGBUS to userspace instead of panic.
     * The U/S bit describes the privilege level of the access, so it is the
     * authoritative user-fault signal even when the address itself is in the
     * kernel half (for example, a user passing a kernel pointer to a load).
     * Panicking here would let ring 3 crash the kernel with a bad address. */
    if (error_code & 0x4) {
        terminate_user_memory_fault(SIGSEGV, "[vmm] Invalid user memory access\n");
    }
    
    /* Kernel page fault - panic */
    serial_printf("[vmm] FATAL Kernel page fault at 0x%x (error code: 0x%x)\n", 
                 faulting_addr, error_code);

    /* Dump the page-table entries for the faulting address to aid diagnosis */
    uint64_t fp_pml4 = (faulting_addr >> 39) & 0x1FF;
    uint64_t fp_pdpt = (faulting_addr >> 30) & 0x1FF;
    uint64_t fp_pd   = (faulting_addr >> 21) & 0x1FF;
    uint64_t fp_pt   = (faulting_addr >> 12) & 0x1FF;
    serial_puts("[vmm] Fault indices: PML4="); serial_puthex64(fp_pml4);
    serial_puts(" PDPT="); serial_puthex64(fp_pdpt);
    serial_puts(" PD="); serial_puthex64(fp_pd);
    serial_puts(" PT="); serial_puthex64(fp_pt); serial_puts("\n");

    uint64_t pml4_entry = pt_wrapper.pml4[fp_pml4];
    serial_puts("[vmm] pml4[idx] = "); serial_puthex64(pml4_entry); serial_puts("\n");
    if (pml4_entry & PTE_PRESENT) {
        uint64_t *pdpt = (uint64_t*)((pml4_entry & ~0xFFF) + KERNEL_BASE);
        serial_puts("[vmm] pdpt[idx] = "); serial_puthex64(pdpt[fp_pdpt]); serial_puts("\n");
        if (pdpt[fp_pdpt] & PTE_PRESENT) {
            uint64_t *pd = (uint64_t*)(((pdpt[fp_pdpt]) & ~0xFFF) + KERNEL_BASE);
            serial_puts("[vmm] pd[idx] = "); serial_puthex64(pd[fp_pd]); serial_puts("\n");
            if (pd[fp_pd] & PTE_PRESENT) {
                uint64_t *pt_table = (uint64_t*)(((pd[fp_pd]) & ~0xFFF) + KERNEL_BASE);
                serial_puts("[vmm] pt[idx] = "); serial_puthex64(pt_table[fp_pt]); serial_puts("\n");
            }
        }
    }
    
    if (!(error_code & 0x1)) {
        serial_puts("[vmm] Page not present\n");
    }
    if (error_code & 0x2) {
        serial_puts("[vmm] Write access\n");
    }
    if (error_code & 0x4) {
        serial_puts("[vmm] User mode access\n");
    }
    if (error_code & 0x8) {
        serial_puts("[vmm] Reserved bit violation\n");
    }
    
    PANIC("Invalid page fault");
}

static void discard_lower_page_tables(page_table_t* pt) {
    for (int pml4_idx = 0; pml4_idx < 256; pml4_idx++) {
        uint64_t pml4e = pt->pml4[pml4_idx];
        if (!(pml4e & PTE_PRESENT)) continue;

        uint64_t pdpt_phys = pml4e & ~0xFFFULL;
        uint64_t* pdpt = (uint64_t*)(pdpt_phys + KERNEL_BASE);
        for (int pdpt_idx = 0; pdpt_idx < 512; pdpt_idx++) {
            uint64_t pdpte = pdpt[pdpt_idx];
            if (!(pdpte & PTE_PRESENT) || (pdpte & PTE_PS)) continue;

            uint64_t pd_phys = pdpte & ~0xFFFULL;
            uint64_t* pd = (uint64_t*)(pd_phys + KERNEL_BASE);
            for (int pd_idx = 0; pd_idx < 512; pd_idx++) {
                uint64_t pde = pd[pd_idx];
                if (!(pde & PTE_PRESENT) || (pde & PTE_PS)) continue;
                if (paging_free_frame(pde & ~0xFFFULL) != 0) {
                    serial_puts("[vmm_clone] Failed to release copied PT\n");
                }
            }
            if (paging_free_frame(pd_phys) != 0) {
                serial_puts("[vmm_clone] Failed to release copied PD\n");
            }
        }
        if (paging_free_frame(pdpt_phys) != 0) {
            serial_puts("[vmm_clone] Failed to release copied PDPT\n");
        }
        pt->pml4[pml4_idx] = 0;
    }
}

page_table_t* vmm_clone_page_table(page_table_t* src) {
    if (!src) return NULL;
    
    page_table_t* dst = vmm_create_page_table();
    if (!dst) return NULL;
    discard_lower_page_tables(dst);
    
    /* Deep-clone user-space mappings (lower half, PML4 entries 0-255).
     * For CoW fork: parent and child share physical pages but each gets
     * their own page-table pages. PTEs are write-protected + PTE_COW set
     * so the first write triggers a CoW fault and copies the page. */
    for (int pml4_idx = 0; pml4_idx < 256; pml4_idx++) {
        uint64_t pml4e = src->pml4[pml4_idx];
        if (!(pml4e & PTE_PRESENT)) continue;

        /* Copy PML4 entry with PTE_USER preserved, but clear write on PTEs below */
        uint64_t pdpt_phys = pml4e & ~0xFFF;
        uint64_t* src_pdpt = (uint64_t*)(pdpt_phys + KERNEL_BASE);

        /* Allocate new PDPT page for child */
        uint64_t new_pdpt_frame = paging_alloc_frame();
        if (!new_pdpt_frame) {
            serial_puts("[vmm_clone] OOM allocating PDPT\n");
            vmm_destroy_page_table(dst);
            return NULL;
        }
        memset((void*)(new_pdpt_frame + KERNEL_BASE), 0, 4096);
        uint64_t* dst_pdpt = (uint64_t*)(new_pdpt_frame + KERNEL_BASE);

        /* Update dst PML4 entry: present, user, points to new PDPT */
        safe_write_pte(&dst->pml4[pml4_idx],
                       new_pdpt_frame | PTE_PRESENT | PTE_WRITE | PTE_USER,
                       "clone:pml4");

        for (int pdpt_idx = 0; pdpt_idx < 512; pdpt_idx++) {
            uint64_t pdpte = src_pdpt[pdpt_idx];
            if (!(pdpte & PTE_PRESENT)) continue;
            if (pdpte & PTE_PS) {
                dst_pdpt[pdpt_idx] = pdpte;
                continue;
            }

            uint64_t pd_phys = pdpte & ~0xFFF;
            uint64_t* src_pd = (uint64_t*)(pd_phys + KERNEL_BASE);

            /* Allocate new PD page for child */
            uint64_t new_pd_frame = paging_alloc_frame();
            if (!new_pd_frame) {
                serial_puts("[vmm_clone] OOM allocating PD\n");
                vmm_destroy_page_table(dst);
                return NULL;
            }
            memset((void*)(new_pd_frame + KERNEL_BASE), 0, 4096);
            uint64_t* dst_pd = (uint64_t*)(new_pd_frame + KERNEL_BASE);

            /* Update dst PDPT entry */
            safe_write_pte(&dst_pdpt[pdpt_idx],
                           new_pd_frame | PTE_PRESENT | PTE_WRITE | PTE_USER,
                           "clone:pdpt");

            for (int pd_idx = 0; pd_idx < 512; pd_idx++) {
                uint64_t pde = src_pd[pd_idx];
                if (!(pde & PTE_PRESENT)) continue;

                if (pde & PTE_PS) {
                    dst_pd[pd_idx] = pde;
                    continue;
                }

                uint64_t pt_phys = pde & ~0xFFF;
                uint64_t* src_pt = (uint64_t*)(pt_phys + KERNEL_BASE);

                /* Allocate new PT page for child */
                uint64_t new_pt_frame = paging_alloc_frame();
                if (!new_pt_frame) {
                    serial_puts("[vmm_clone] OOM allocating PT\n");
                    vmm_destroy_page_table(dst);
                    return NULL;
                }
                memset((void*)(new_pt_frame + KERNEL_BASE), 0, 4096);
                uint64_t* dst_pt = (uint64_t*)(new_pt_frame + KERNEL_BASE);

                /* Update dst PD entry */
                safe_write_pte(&dst_pd[pd_idx],
                               new_pt_frame | PTE_PRESENT | PTE_WRITE | PTE_USER,
                               "clone:pd");

                for (int pt_idx = 0; pt_idx < 512; pt_idx++) {
                    uint64_t pte = src_pt[pt_idx];
                    if (!(pte & PTE_PRESENT)) continue;

                    uint64_t child_pte = pte;
                    if (pte & PTE_FILE) {
                        /* File-backed MAP_SHARED alias: both tasks keep the
                         * same frame so writes stay visible, matching shared
                         * mapping semantics. The mmap layer reference-counts
                         * the frame once per address space. */
                        child_pte = pte;
                    } else if ((pte & PTE_USER) && ((pte & PTE_WRITE) || (pte & PTE_COW))) {
                        child_pte = (pte & ~(PTE_WRITE | PTE_SHARED)) | PTE_COW;
                    } else if ((pte & (PTE_USER | PTE_OWNED)) ==
                               (PTE_USER | PTE_OWNED)) {
                        child_pte = pte | PTE_SHARED;
                    }
                    safe_write_pte(&dst_pt[pt_idx], child_pte, "clone:pte");
                }
            }
        }
    }

    /* Copy kernel-space PML4 entries (256-511) as-is so kernel addresses
     * remain accessible when running tasks with this cloned page table. */
    for (int pml4_idx = 256; pml4_idx < 512; pml4_idx++) {
        safe_write_pte(&dst->pml4[pml4_idx], src->pml4[pml4_idx], "clone:pml4_kernel");
    }

    /* Protect the parent's writable user pages only after the clone is
     * complete, so allocation failure cannot leave untracked CoW entries. */
    for (int pml4_idx = 0; pml4_idx < 256; pml4_idx++) {
        uint64_t pml4e = src->pml4[pml4_idx];
        if (!(pml4e & PTE_PRESENT)) continue;
        uint64_t* pdpt = (uint64_t*)((pml4e & ~0xFFF) + KERNEL_BASE);
        for (int pdpt_idx = 0; pdpt_idx < 512; pdpt_idx++) {
            uint64_t pdpte = pdpt[pdpt_idx];
            if (!(pdpte & PTE_PRESENT) || (pdpte & PTE_PS)) continue;
            uint64_t* pd = (uint64_t*)((pdpte & ~0xFFF) + KERNEL_BASE);
            for (int pd_idx = 0; pd_idx < 512; pd_idx++) {
                uint64_t pde = pd[pd_idx];
                if (!(pde & PTE_PRESENT) || (pde & PTE_PS)) continue;
                uint64_t* pt_table = (uint64_t*)((pde & ~0xFFF) + KERNEL_BASE);
                for (int pt_idx = 0; pt_idx < 512; pt_idx++) {
                    uint64_t pte = pt_table[pt_idx];
                    if ((pte & (PTE_PRESENT | PTE_USER)) !=
                        (PTE_PRESENT | PTE_USER)) continue;

                    if (pte & PTE_FILE) {
                        /* Shared file alias: leave it writable and unmarked so
                         * parent and child keep observing each other's writes.
                         * The mmap layer retains one reference per address
                         * space (see sys_mmap_retain_pages). */
                        continue;
                    }

                    uint64_t shared_pte = pte;
                    if ((pte & PTE_WRITE) || (pte & PTE_COW)) {
                        shared_pte = (pte & ~(PTE_WRITE | PTE_SHARED)) | PTE_COW;
                    } else if (pte & PTE_OWNED) {
                        shared_pte = pte | PTE_SHARED;
                    } else {
                        continue;
                    }
                    safe_write_pte(&pt_table[pt_idx], shared_pte, "clone:parent_pte_shared");
                    uint64_t vaddr = ((uint64_t)pml4_idx << 39) |
                                     ((uint64_t)pdpt_idx << 30) |
                                     ((uint64_t)pd_idx << 21) |
                                     ((uint64_t)pt_idx << 12);
                    __asm__ __volatile__("invlpg (%0)" : : "r"(vaddr) : "memory");
                }
            }
        }
    }
    
    return dst;
}

int vmm_setup_user_stack(page_table_t* pt, uint64_t* stack_top_out) {
    if (!pt || !stack_top_out) return -1;
    
    /* User stack: top at USER_STACK_TOP, size USER_STACK_SIZE */
    /* Note: Stack grows down, so we don't allocate pages yet */
    /* Pages will be allocated on-demand via page faults */
    
    *stack_top_out = USER_STACK_TOP;
    return 0;
}
