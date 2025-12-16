#include "elf.h"
#include "fs/btrfs.h"
#include "serial.h"
#include "string.h"
#include "heap.h"
#include "vmm.h"
#include "paging.h"

/* Minimal ELF loader: parse header, load PT_LOAD segments, set entry point */
int elf_load(const char* path, task_t* task, uint64_t* entry_out) {
    if (!task || !entry_out) {
        return -1;
    }

    /* Open ELF file and read header */
    int fd = btrfs_open(path);
    if (fd < 0) {
        serial_printf("[elf] Cannot open %s\n", path);
        return -1;
    }
    if (btrfs_seek(fd, 0) != 0) {
        serial_printf("[elf] Seek failed for %s\n", path);
        return -1;
    }
    elf64_hdr_t hdr;
    int ret = btrfs_read(fd, &hdr, sizeof(elf64_hdr_t));
    if (ret < (int)sizeof(elf64_hdr_t)) {
        serial_printf("[elf] Failed to read ELF header from %s\n", path);
        return -1;
    }

    /* Validate ELF magic */
    if (*(uint32_t*)hdr.e_ident != ELF_MAGIC) {
        serial_printf("[elf] Invalid ELF magic in %s\n", path);
        return -1;
    }

    /* Check for 64-bit little-endian executable */
    if (hdr.e_ident[4] != ELF_CLASS_64 || hdr.e_ident[5] != ELF_DATA_LE) {
        serial_printf("[elf] ELF must be 64-bit little-endian\n");
        return -1;
    }

    if (hdr.e_type != ET_EXEC) {
        serial_printf("[elf] ELF must be executable type\n");
        return -1;
    }

    if (hdr.e_machine != EM_X86_64) {
        serial_printf("[elf] ELF must be x86-64\n");
        return -1;
    }

    serial_printf("[elf] Loading %s: entry=0x%lx, %d program headers\n",
                  path, hdr.e_entry, hdr.e_phnum);

    /* Ensure task is in user mode with a page table */
    if (task->ring != 3 || !task->page_table) {
        serial_printf("[elf] Task must be in user mode with page table\n");
        return -1;
    }

    /* Load PT_LOAD segments */
    for (uint32_t i = 0; i < hdr.e_phnum; i++) {
        /* Read program header directly from file */
        uint64_t phdr_off = hdr.e_phoff + (i * hdr.e_phentsize);
        if (btrfs_seek(fd, phdr_off) != 0) {
            serial_printf("[elf] Seek to PHDR failed at off=%lu\n", phdr_off);
            return -1;
        }
        elf64_phdr_t phdr;
        if (btrfs_read(fd, &phdr, sizeof(elf64_phdr_t)) < (int)sizeof(elf64_phdr_t)) {
            serial_puts("[elf] Failed to read program header\n");
            return -1;
        }

        if (phdr.p_type != PT_LOAD) {
            continue; /* Skip non-loadable segments */
        }
        serial_printf("[elf] Loading segment %d: vaddr=0x%lx, filesz=%lu, memsz=%lu\n",
                      i, phdr.p_vaddr, phdr.p_filesz, phdr.p_memsz);

        /* Map pages for segment */
        uint64_t flags = PTE_PRESENT | PTE_USER | ((phdr.p_flags & 2) ? PTE_WRITE : 0);
        uint64_t vstart = phdr.p_vaddr & ~0xFFFULL;
        uint64_t vend = (phdr.p_vaddr + phdr.p_memsz + 0xFFFULL) & ~0xFFFULL;
        for (uint64_t va = vstart; va < vend; va += 4096ULL) {
            uint64_t paddr = paging_alloc_frame();
            if (!paddr) { serial_puts("[elf] OOM mapping segment\n"); return -1; }
            if (vmm_map_page((page_table_t*)task->page_table, va, paddr, flags) != 0) {
                serial_puts("[elf] vmm_map_page failed\n"); return -1;
            }
            memset((void*)va, 0, 4096);
        }

        /* Load file data */
        if (phdr.p_filesz > 0) {
            if (btrfs_seek(fd, phdr.p_offset) != 0) {
                serial_puts("[elf] Seek to segment offset failed\n"); return -1;
            }
            uint8_t* seg = (uint8_t*)malloc((size_t)phdr.p_filesz);
            if (!seg) { serial_puts("[elf] OOM for segment buffer\n"); return -1; }
            int n = btrfs_read(fd, seg, (uint32_t)phdr.p_filesz);
            if (n < (int)phdr.p_filesz) { free(seg); serial_puts("[elf] Segment read short\n"); return -1; }
            memcpy((void*)phdr.p_vaddr, seg, (size_t)phdr.p_filesz);
            free(seg);
        }
        /* BSS is already zero due to memset above */
    }

    *entry_out = hdr.e_entry;
    task_set_entry(task, (void (*)(void))hdr.e_entry);
    serial_printf("[elf] ELF load complete; entry point set to 0x%lx\n", hdr.e_entry);
    btrfs_close_file(fd);
    return 0;
}
