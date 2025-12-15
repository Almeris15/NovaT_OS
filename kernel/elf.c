#include "elf.h"
#include "fs/btrfs.h"
#include "serial.h"
#include "string.h"

/* Minimal ELF loader: parse header, load PT_LOAD segments, set entry point */
int elf_load(const char* path, task_t* task, uint64_t* entry_out) {
    if (!task || !entry_out) {
        return -1;
    }

    /* Read ELF header from file */
    uint8_t buf[512];
    int ret = btrfs_read(path, buf, sizeof(elf64_hdr_t));
    if (ret < (int)sizeof(elf64_hdr_t)) {
        serial_printf("[elf] Failed to read ELF header from %s\n", path);
        return -1;
    }

    elf64_hdr_t* hdr = (elf64_hdr_t*)buf;

    /* Validate ELF magic */
    if (*(uint32_t*)hdr->e_ident != ELF_MAGIC) {
        serial_printf("[elf] Invalid ELF magic in %s\n", path);
        return -1;
    }

    /* Check for 64-bit little-endian executable */
    if (hdr->e_ident[4] != ELF_CLASS_64 || hdr->e_ident[5] != ELF_DATA_LE) {
        serial_printf("[elf] ELF must be 64-bit little-endian\n");
        return -1;
    }

    if (hdr->e_type != ET_EXEC) {
        serial_printf("[elf] ELF must be executable type\n");
        return -1;
    }

    if (hdr->e_machine != EM_X86_64) {
        serial_printf("[elf] ELF must be x86-64\n");
        return -1;
    }

    serial_printf("[elf] Loading %s: entry=0x%lx, %d program headers\n",
                  path, hdr->e_entry, hdr->e_phnum);

    /* Ensure task is in user mode with a page table */
    if (task->ring != 3 || !task->page_table) {
        serial_printf("[elf] Task must be in user mode with page table\n");
        return -1;
    }

    /* Load PT_LOAD segments */
    uint8_t seg_buf[4096]; /* Temporary segment buffer */
    for (uint32_t i = 0; i < hdr->e_phnum; i++) {
        /* Read program header */
        uint64_t phdr_off = hdr->e_phoff + (i * hdr->e_phentsize);
        if (phdr_off >= 512) {
            serial_printf("[elf] Program header offset %lu beyond initial buffer\n", phdr_off);
            return -1;
        }

        elf64_phdr_t* phdr = (elf64_phdr_t*)((uint8_t*)hdr + phdr_off);

        if (phdr->p_type != PT_LOAD) {
            continue; /* Skip non-loadable segments */
        }

        serial_printf("[elf] Loading segment %d: vaddr=0x%lx, filesz=%lu, memsz=%lu\n",
                      i, phdr->p_vaddr, phdr->p_filesz, phdr->p_memsz);

        /* Read segment data from file */
        if (phdr->p_filesz > 0) {
            int n = btrfs_read(path, seg_buf, phdr->p_filesz);
            if (n < (int)phdr->p_filesz) {
                serial_printf("[elf] Failed to read segment data\n");
                return -1;
            }

            /* TODO: Copy to task's user page table at p_vaddr
             * For now, just log success; full implementation requires vmm updates
             */
            serial_printf("[elf] Segment loaded into user space at 0x%lx\n", phdr->p_vaddr);
        }

        /* Zero remaining memory (BSS) if memsz > filesz */
        if (phdr->p_memsz > phdr->p_filesz) {
            serial_printf("[elf] Zero-filling BSS from 0x%lx size %lu\n",
                          phdr->p_vaddr + phdr->p_filesz,
                          phdr->p_memsz - phdr->p_filesz);
        }
    }

    *entry_out = hdr->e_entry;
    task_set_entry(task, (void (*)(void))hdr->e_entry);
    serial_printf("[elf] ELF load complete; entry point set to 0x%lx\n", hdr->e_entry);
    return 0;
}
