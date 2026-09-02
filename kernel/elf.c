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
        /* Sanity: filesz should not exceed memsz */
        if (phdr.p_filesz > phdr.p_memsz) {
            serial_puts("[elf] Program header filesz > memsz\n");
            return -1;
        }
        serial_printf("[elf] Loading segment %d: vaddr=0x%lx, filesz=%lu, memsz=%lu\n",
                      i, phdr.p_vaddr, phdr.p_filesz, phdr.p_memsz);

        /* Map pages for segment */
        uint64_t flags = PTE_PRESENT | PTE_USER | ((phdr.p_flags & 2) ? PTE_WRITE : 0);
        /* Enforce DEP: mark non-executable segments with NX */
        if ((phdr.p_flags & 1) == 0) { /* PF_X not set */
            flags |= PAGE_NX;
        }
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

/* ELF loader with argc/argv support */
/* Marshals command-line arguments on user stack following x86-64 ABI:
   rdi = argc, rsi = pointer to argv array on stack */
int elf_load_with_args(const char* path, task_t* task, uint64_t* entry_out, 
                        int argc, const char** argv) {
    if (!task || !entry_out || argc < 0) {
        return -1;
    }

    /* First load the ELF binary normally */
    if (elf_load(path, task, entry_out) != 0) {
        return -1;
    }

    /* Calculate total stack space needed:
       - argv array: (argc+1)*8 bytes (pointers + NULL terminator)
       - argv strings: sum of all string lengths + null terminators
       - Padding for alignment */
    uint32_t argv_size = (argc + 1) * 8;  /* pointer array + NULL */
    uint32_t strings_size = 0;
    for (int i = 0; i < argc; i++) {
        if (argv[i]) {
            strings_size += strlen(argv[i]) + 1;  /* include null terminator */
        }
    }
    uint32_t total_stack_needed = argv_size + strings_size;

    /* User stack typically grows from high addresses downward.
       Use a safe default: 0x7FFF0000 as stack base (can grow down from there)
       Place argv data near top of user space, working downward */
    uint64_t stack_base = 0x7FFF0000;
    /* Prevent underflow and ensure argv area stays in user space */
    if ((uint64_t)total_stack_needed >= stack_base) {
        serial_puts("[elf] argv data too large for stack\n");
        return -1;
    }
    uint64_t argv_ptr = stack_base - total_stack_needed;
    if (argv_ptr + total_stack_needed >= KERNEL_BASE) {
        serial_puts("[elf] argv placement would cross into kernel space\n");
        return -1;
    }
    
    /* Map the stack region if not already mapped */
    uint64_t flags = PTE_PRESENT | PTE_USER | PTE_WRITE;
    uint64_t stack_page_start = (argv_ptr & ~0xFFFULL);
    uint64_t stack_page_end = ((stack_base + 0xFFFULL) & ~0xFFFULL);
    
    for (uint64_t va = stack_page_start; va < stack_page_end; va += 4096ULL) {
        /* Check if page already mapped before allocating */
        uint64_t existing = vmm_get_physical((page_table_t*)task->page_table, va);
        if (!existing) {
            uint64_t paddr = paging_alloc_frame();
            if (!paddr) {
                serial_puts("[elf] OOM mapping argv stack\n");
                return -1;
            }
            if (vmm_map_page((page_table_t*)task->page_table, va, paddr, flags) != 0) {
                serial_puts("[elf] vmm_map_page failed for argv stack\n");
                return -1;
            }
            memset((void*)va, 0, 4096);
        }
    }

    /* Copy argv strings and pointers to stack */
    uint64_t string_ptr = argv_ptr + argv_size;  /* strings start after array */
    uint64_t* argv_array = (uint64_t*)argv_ptr;

    for (int i = 0; i < argc; i++) {
        if (argv[i]) {
            size_t len = strlen(argv[i]) + 1;
            /* Guard the destination size when copying argv strings */
            size_t dest_size = (size_t)(stack_base - string_ptr);
            if (len > dest_size) {
                serial_puts("[elf] argv string too large\n");
                return -1;
            }
            if (safe_memcpy((void*)string_ptr, dest_size, argv[i], len) != 0) {
                serial_puts("[elf] safe_memcpy failed for argv\n");
                return -1;
            }
            argv_array[i] = string_ptr;
            string_ptr += len;
        } else {
            argv_array[i] = 0;
        }
    }
    argv_array[argc] = 0;  /* NULL-terminate argv array */

    /* Set x86-64 System V ABI calling convention for user entry point:
       rdi = argc, rsi = &argv (pointer to argv array)
       These will be passed when the task first enters user mode */
    task_set_args(task, argc, argv_ptr);

    serial_printf("[elf] argc/argv marshaled: argc=%d, argv_ptr=0x%lx\n", argc, argv_ptr);
    return 0;
}
