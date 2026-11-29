#include <exec/elf.h>
#include <fs/btrfs.h>
#include <drivers/serial.h>
#include <lib/string.h>
#include <mm/heap.h>
#include <mm/vmm.h>
#include <mm/paging.h>

static int copy_to_address_space(page_table_t* page_table, uint64_t dest,
                                 const void* src, size_t size) {
    const uint8_t* source = (const uint8_t*)src;
    while (size > 0) {
        uint64_t physical = vmm_get_physical(page_table, dest);
        if (!physical) return -1;

        size_t page_offset = (size_t)(dest & 0xFFFULL);
        size_t chunk_size = 4096 - page_offset;
        if (chunk_size > size) chunk_size = size;
        uint64_t physical_page = physical & ~0xFFFULL;
        memcpy((void*)(physical_page + KERNEL_BASE + page_offset), source, chunk_size);
        dest += chunk_size;
        source += chunk_size;
        size -= chunk_size;
    }
    return 0;
}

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

    if (hdr.e_type != ET_EXEC && hdr.e_type != ET_DYN) {
        serial_printf("[elf] ELF must be executable (ET_EXEC) or PIE (ET_DYN), got %d\n",
                      hdr.e_type);
        return -1;
    }

    if (hdr.e_machine != EM_X86_64) {
        serial_printf("[elf] ELF must be x86-64\n");
        return -1;
    }

    /* PIE (ET_DYN, e.g. musl static-pie / -pie) loads with a fixed bias.
     * Phase 1: no ASLR, deterministic base for debuggability. */
    uint64_t load_bias = (hdr.e_type == ET_DYN) ? ELF_PIE_BASE : 0;
    uint64_t entry = hdr.e_entry + load_bias;

    serial_printf("[elf] Loading %s: entry=0x%lx (%s, bias=0x%lx), %d program headers\n",
                  path, entry,
                  hdr.e_type == ET_DYN ? "PIE" : "EXEC",
                  load_bias, hdr.e_phnum);

    /* Ensure task is in user mode with a page table */
    if (task->ring != 3 || !task->page_table) {
        serial_printf("[elf] Task must be in user mode with page table\n");
        return -1;
    }

    /* Track highest mapped address for brk init + AT_PHDR auxv */
    uint64_t load_end = 0;
    uint64_t phdr_vaddr = 0;

    /* Load PT_LOAD segments (plus musl-relevant notes) */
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

        if (phdr.p_type == PT_INTERP) {
            /* Dynamic binary: record interpreter path for ld.so.
             * Phase 1: static musl works; dynamic needs user_prog/ldso. */
            char interp[128];
            memset(interp, 0, sizeof(interp));
            uint64_t n = phdr.p_filesz < sizeof(interp) - 1 ? phdr.p_filesz : sizeof(interp) - 1;
            if (btrfs_seek(fd, phdr.p_offset) == 0 &&
                btrfs_read(fd, interp, (uint32_t)n) == (int)n) {
                serial_printf("[elf] PT_INTERP: %s (dynamic linking required)\n", interp);
            } else {
                serial_puts("[elf] PT_INTERP present (unreadable path)\n");
            }
            continue;
        }

        if (phdr.p_type == PT_TLS) {
            /* musl uses TLS (FS base via arch_prctl). Phase 1: log; the
             * runtime sets FS via sys_arch_prctl after _start. */
            serial_printf("[elf] PT_TLS: vaddr=0x%lx, filesz=%lu, memsz=%lu\n",
                          phdr.p_vaddr + load_bias, phdr.p_filesz, phdr.p_memsz);
            continue;
        }

        if (phdr.p_type == PT_GNU_STACK) {
            serial_puts("[elf] PT_GNU_STACK noted\n");
            continue;
        }

        if (phdr.p_type != PT_LOAD) {
            continue; /* Skip other non-loadable segments */
        }
        /* Sanity: filesz should not exceed memsz */
        if (phdr.p_filesz > phdr.p_memsz) {
            serial_puts("[elf] Program header filesz > memsz\n");
            return -1;
        }
        if ((phdr.p_flags & 3) == 3) {
            serial_puts("[elf] Rejecting writable+executable segment (W^X)\n");
            return -1;
        }

        uint64_t seg_vaddr = phdr.p_vaddr + load_bias;
        serial_printf("[elf] Loading segment %d: vaddr=0x%lx, filesz=%lu, memsz=%lu\n",
                      i, seg_vaddr, phdr.p_filesz, phdr.p_memsz);

        /* Map pages for segment */
        uint64_t flags = PTE_PRESENT | PTE_USER | ((phdr.p_flags & 2) ? PTE_WRITE : 0);
        /* Enforce DEP: mark non-executable segments with NX */
        if ((phdr.p_flags & 1) == 0) { /* PF_X not set */
            flags |= PAGE_NX;
        }
        uint64_t vstart = seg_vaddr & ~0xFFFULL;
        uint64_t vend = (seg_vaddr + phdr.p_memsz + 0xFFFULL) & ~0xFFFULL;
        for (uint64_t va = vstart; va < vend; va += 4096ULL) {
            uint64_t paddr = paging_alloc_frame();
            if (!paddr) { serial_puts("[elf] OOM mapping segment\n"); return -1; }
            if (vmm_map_page((page_table_t*)task->page_table, va, paddr, flags) != 0) {
                if (paging_free_frame(paddr) != 0) {
                    serial_puts("[elf] Failed to release unmapped segment frame\n");
                }
                serial_puts("[elf] vmm_map_page failed\n"); return -1;
            }
            memset((void*)(paddr + KERNEL_BASE), 0, 4096);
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
            if (copy_to_address_space((page_table_t*)task->page_table,
                                      seg_vaddr, seg, (size_t)phdr.p_filesz) != 0) {
                free(seg);
                serial_puts("[elf] Failed to copy segment into address space\n");
                return -1;
            }
            free(seg);
        }
        /* BSS is already zero due to memset above */

        uint64_t seg_end = seg_vaddr + phdr.p_memsz;
        if (seg_end > load_end) load_end = seg_end;
        if (phdr.p_offset <= hdr.e_phoff && hdr.e_phoff < phdr.p_offset + phdr.p_filesz) {
            phdr_vaddr = seg_vaddr + (hdr.e_phoff - phdr.p_offset);
        }
    }

    /* Init musl brk: first page-aligned address after loaded image. */
    {
        uint64_t brk = (load_end + 4095) & ~4095ULL;
        if (brk < 0x800000ULL) brk = 0x800000ULL; /* keep clear of 0x400000 image */
        task->brk_base = brk;
        task->brk_current = brk;
        task->fs_base = 0;
        task->tid_address = NULL;
    }

    /* Stash PHDR location for AUXV setup in elf_load_with_args. */
    task->context.r10 = phdr_vaddr;       /* temp carrier: AT_PHDR */
    task->context.r11 = hdr.e_phnum;      /* temp carrier: AT_PHNUM */
    task->context.r12 = hdr.e_phentsize;  /* temp carrier: AT_PHENT */

    *entry_out = entry;
    task_set_entry(task, (void (*)(void))entry);
    serial_printf("[elf] ELF load complete; entry point set to 0x%lx\n", entry);
    btrfs_close_file(fd);
    return 0;
}

/* ============================================================
 * ELF load from memory buffer (for embedded user programs)
 * Same as elf_load() but reads from an in-memory ELF image
 * instead of opening a file via btrfs.
 * ============================================================ */

int elf_load_from_memory(const void* data, size_t size, task_t* task, uint64_t* entry_out) {
    if (!data || !task || !entry_out) {
        return -1;
    }
    if (size < sizeof(elf64_hdr_t)) {
        serial_puts("[elf] memory buffer too small for ELF header\n");
        return -1;
    }

    const uint8_t* buf = (const uint8_t*)data;
    const elf64_hdr_t* hdr = (const elf64_hdr_t*)buf;

    /* Validate ELF magic */
    if (*(uint32_t*)hdr->e_ident != ELF_MAGIC) {
        serial_puts("[elf] Invalid ELF magic in memory image\n");
        return -1;
    }

    /* Check for 64-bit little-endian executable */
    if (hdr->e_ident[4] != ELF_CLASS_64 || hdr->e_ident[5] != ELF_DATA_LE) {
        serial_puts("[elf] ELF must be 64-bit little-endian\n");
        return -1;
    }

    if (hdr->e_type != ET_EXEC && hdr->e_type != ET_DYN) {
        serial_puts("[elf] ELF must be executable (ET_EXEC) or PIE (ET_DYN)\n");
        return -1;
    }

    if (hdr->e_machine != EM_X86_64) {
        serial_puts("[elf] ELF must be x86-64\n");
        return -1;
    }

    /* PIE (ET_DYN) loads with a fixed bias */
    uint64_t load_bias = (hdr->e_type == ET_DYN) ? ELF_PIE_BASE : 0;
    uint64_t entry = hdr->e_entry + load_bias;

    serial_puts("[elf] Loading from memory: entry=");
    /* Print entry as hex manually to avoid serial_printf %lx issues */
    for (int i = 60; i >= 0; i -= 4) {
        uint8_t nib = (uint8_t)((entry >> i) & 0xF);
        serial_putc(nib < 10 ? '0' + nib : 'a' + nib - 10);
    }
    serial_puts(" (");
    serial_puts(hdr->e_type == ET_DYN ? "PIE" : "EXEC");
    serial_puts("), bias=");
    for (int i = 60; i >= 0; i -= 4) {
        uint8_t nib = (uint8_t)((load_bias >> i) & 0xF);
        serial_putc(nib < 10 ? '0' + nib : 'a' + nib - 10);
    }
    serial_puts("), ");
    {
        char phbuf[8];
        int phn = (int)hdr->e_phnum;
        int idx = 0;
        if (phn == 0) { serial_putc('0'); }
        else {
            while (phn > 0) { phbuf[idx++] = '0' + (phn % 10); phn /= 10; }
            while (idx > 0) serial_putc(phbuf[--idx]);
        }
    }
    serial_puts(" program headers\n");

    /* Ensure task is in user mode with a page table */
    if (task->ring != 3 || !task->page_table) {
        serial_puts("[elf] Task must be in user mode with page table\n");
        return -1;
    }

    /* Track highest mapped address for brk init */
    uint64_t load_end = 0;
    uint64_t phdr_vaddr = 0;

    /* Load PT_LOAD segments */
    for (uint32_t i = 0; i < hdr->e_phnum; i++) {
        uint64_t phdr_off = hdr->e_phoff + (i * hdr->e_phentsize);
        if (phdr_off + sizeof(elf64_phdr_t) > size) {
            serial_puts("[elf] Program header beyond buffer\n");
            return -1;
        }
        const elf64_phdr_t* phdr = (const elf64_phdr_t*)(buf + phdr_off);

        if (phdr->p_type != PT_LOAD) {
            continue; /* Skip PT_INTERP, PT_TLS, PT_GNU_STACK, etc. */
        }

        if (phdr->p_filesz > phdr->p_memsz) {
            serial_puts("[elf] Program header filesz > memsz\n");
            return -1;
        }
        if ((phdr->p_flags & 3) == 3) {
            serial_puts("[elf] Rejecting writable+executable segment (W^X)\n");
            return -1;
        }

        uint64_t seg_vaddr = phdr->p_vaddr + load_bias;

        /* Map segment pages only in the task address space. Kernel writes use
         * the physical direct map so user pages are not exposed in the kernel
         * page table. */
        uint64_t flags = PTE_PRESENT | PTE_USER | ((phdr->p_flags & 2) ? PTE_WRITE : 0);
        if ((phdr->p_flags & 1) == 0) { /* PF_X not set */
            flags |= PAGE_NX;
        }
        uint64_t vstart = seg_vaddr & ~0xFFFULL;
        uint64_t vend = (seg_vaddr + phdr->p_memsz + 0xFFFULL) & ~0xFFFULL;
        for (uint64_t va = vstart; va < vend; va += 4096ULL) {
            uint64_t paddr = paging_alloc_frame();
            if (!paddr || paddr < 0x100000ULL || paddr >= 0x100000000ULL) {
                return -1;
            }
            if (vmm_map_page((page_table_t*)task->page_table, va, paddr, flags) != 0) {
                if (paging_free_frame(paddr) != 0) {
                    serial_puts("[elf] Failed to release unmapped segment frame\n");
                }
                return -1;
            }
            memset((void*)(paddr + KERNEL_BASE), 0, 4096);
        }

        /* Load file data from memory buffer via kernel mapping */
        if (phdr->p_filesz > 0) {
            uint64_t file_off = phdr->p_offset;
            if (file_off + phdr->p_filesz > size) {
                return -1;
            }
            if (copy_to_address_space((page_table_t*)task->page_table,
                                      seg_vaddr, buf + file_off,
                                      (size_t)phdr->p_filesz) != 0) {
                serial_puts("[elf] Failed to copy segment into address space\n");
                return -1;
            }
        }

        uint64_t seg_end = seg_vaddr + phdr->p_memsz;
        if (seg_end > load_end) load_end = seg_end;
        if (phdr->p_offset <= hdr->e_phoff && hdr->e_phoff < phdr->p_offset + phdr->p_filesz) {
            phdr_vaddr = seg_vaddr + (hdr->e_phoff - phdr->p_offset);
        }
    }

    /* Init musl brk */
    {
        uint64_t brk = (load_end + 4095) & ~4095ULL;
        if (brk < 0x800000ULL) brk = 0x800000ULL; /* keep clear of 0x400000 image */
        task->brk_base = brk;
        task->brk_current = brk;
        task->fs_base = 0;
        task->tid_address = NULL;
    }

    /* Stash PHDR location for AUXV setup in elf_load_with_args. */
    task->context.r10 = phdr_vaddr;       /* temp carrier: AT_PHDR */
    task->context.r11 = hdr->e_phnum;     /* temp carrier: AT_PHNUM */
    task->context.r12 = hdr->e_phentsize; /* temp carrier: AT_PHENT */

    *entry_out = entry;
    task_set_entry(task, (void (*)(void))entry);
    serial_puts("[elf] ELF load from memory complete; entry set to 0x");
    for (int i = 60; i >= 0; i -= 4) {
        uint8_t nib = (uint8_t)((entry >> i) & 0xF);
        serial_putc(nib < 10 ? '0' + nib : 'a' + nib - 10);
    }
    serial_puts("\n");
    return 0;
}

/* ============ Dynamic Linking Support ============ */

/* Parse dynamic section from ELF */
int elf_parse_dynamic(const elf64_dyn_t* dyn, dynlib_t* lib) {
    if (!dyn || !lib) return -1;
    
    for (const elf64_dyn_t* d = dyn; d->d_tag != DT_NULL; d++) {
        switch (d->d_tag) {
            case DT_STRTAB:
                lib->strtab = d->d_un.d_ptr;
                break;
            case DT_STRSZ:
                lib->strsz = d->d_un.d_val;
                break;
            case DT_SYMTAB:
                lib->symtab = d->d_un.d_ptr;
                break;
            case DT_SYMENT:
                lib->syment = d->d_un.d_val;
                break;
            case DT_RELA:
                lib->rela = d->d_un.d_ptr;
                break;
            case DT_RELASZ:
                lib->relasz = d->d_un.d_val;
                break;
            case DT_RELAENT:
                lib->relent = d->d_un.d_val;
                break;
            case DT_JMPREL:
                lib->jmprel = d->d_un.d_ptr;
                break;
            case DT_PLTRELSZ:
                lib->pltrelsz = d->d_un.d_val;
                break;
            case DT_PLTGOT:
                lib->pltgot = d->d_un.d_ptr;
                break;
            case DT_INIT_ARRAY:
                lib->init_array = d->d_un.d_ptr;
                break;
            case DT_INIT_ARRAYSZ:
                lib->init_arraysz = d->d_un.d_val;
                break;
            case DT_FINI_ARRAY:
                lib->fini_array = d->d_un.d_ptr;
                break;
            case DT_FINI_ARRAYSZ:
                lib->fini_arraysz = d->d_un.d_val;
                break;
            case DT_NEEDED:
                /* Store needed library name for later loading */
                break;
        }
    }
    return 0;
}

/* Apply RELA relocations */
int elf_apply_relocations(dynlib_t* lib, const elf64_rela_t* rela, size_t count, uint64_t base) {
    if (!lib || !rela || count == 0) return 0;
    
    serial_printf("[elf] Applying %zu relocations at base 0x%lx\n", count, base);
    
    for (size_t i = 0; i < count; i++) {
        const elf64_rela_t* r = &rela[i];
        uint32_t type = ELF64_R_TYPE(r->r_info);
        uint32_t sym = ELF64_R_SYM(r->r_info);
        
        uint64_t* where = (uint64_t*)(base + r->r_offset);
        uint64_t sym_val = 0;
        
        if (sym != 0) {
            /* Look up symbol value */
            const elf64_sym_t* symtab = (const elf64_sym_t*)lib->symtab;
            
            if (sym < lib->strsz / sizeof(elf64_sym_t)) {
                const elf64_sym_t* s = &symtab[sym];
                sym_val = s->st_value;
                if (ELF64_ST_TYPE(s->st_info) == STT_FUNC || ELF64_ST_TYPE(s->st_info) == STT_OBJECT) {
                    sym_val += base; /* Relative to library base */
                }
            }
        }
        
        switch (type) {
            case R_X86_64_NONE:
                break;
            case R_X86_64_64:
                *where = sym_val + r->r_addend;
                break;
            case R_X86_64_RELATIVE:
                *where = base + r->r_addend;
                break;
            case R_X86_64_JUMP_SLOT:
            case R_X86_64_GLOB_DAT:
                *where = sym_val;
                break;
            case R_X86_64_COPY:
                /* Copy relocation - handled specially */
                break;
            default:
                serial_printf("[elf] Unknown relocation type: %u\n", type);
                break;
        }
    }
    return 0;
}

/* Look up symbol in loaded libraries */
void* elf_lookup_symbol(const char* name, dynlib_t* start) {
    if (!name || !start) return NULL;
    
    for (dynlib_t* lib = start; lib; lib = lib->next) {
        if (!lib->symtab || !lib->strtab) continue;
        
        const elf64_sym_t* symtab = (const elf64_sym_t*)lib->symtab;
        const char* strtab = (const char*)lib->strtab;
        
        /* Simple linear search - in production use hash table */
        size_t max_syms = lib->strsz / sizeof(elf64_sym_t);
        for (size_t i = 1; i < max_syms; i++) { /* Skip first (null) entry */
            const elf64_sym_t* s = &symtab[i];
            if (s->st_name == 0) continue;
            if (s->st_name >= lib->strsz) continue;
            if (ELF64_ST_TYPE(s->st_info) != STT_FUNC &&
                ELF64_ST_TYPE(s->st_info) != STT_OBJECT) continue;
            if (ELF64_ST_BIND(s->st_info) == STB_LOCAL) continue;
            
            if (strcmp(strtab + s->st_name, name) == 0) {
                return (void*)(lib->base_addr + s->st_value);
            }
        }
    }
    return NULL;
}

/* Load shared library via dlopen */
void* dlopen(const char* filename, int flags) {
    (void)flags;
    if (!filename) return NULL;
    
    serial_printf("[dlopen] Loading %s\n", filename);
    
    /* For now, this is a stub. Full implementation would:
     * 1. Find library file (search LD_LIBRARY_PATH)
     * 2. mmap the file
     * 3. Parse ELF header and program headers
     * 4. Load PT_LOAD segments at appropriate addresses
     * 5. Parse .dynamic section
     * 6. Apply relocations
     * 7. Run init_array functions
     * 8. Return handle (dynlib_t*)
     */
    
    serial_puts("[dlopen] Not fully implemented yet\n");
    return NULL;
}

void* dlsym(void* handle, const char* symbol) {
    if (!handle || !symbol) return NULL;
    
    dynlib_t* lib = (dynlib_t*)handle;
    return elf_lookup_symbol(symbol, lib);
}

int dlclose(void* handle) {
    (void)handle;
    serial_puts("[dlclose] Not fully implemented yet\n");
    return 0;
}

/* ELF loader with argc/argv support */
/* Marshals command-line arguments on user stack following x86-64 ABI: */
/* rdi = argc, rsi = pointer to argv array on stack */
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
    uint64_t flags = PTE_PRESENT | PTE_USER | PTE_WRITE | PAGE_NX;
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
                if (paging_free_frame(paddr) != 0) {
                    serial_puts("[elf] Failed to release unmapped argv stack frame\n");
                }
                serial_puts("[elf] vmm_map_page failed for argv stack\n");
                return -1;
            }
            memset((void*)(paddr + KERNEL_BASE), 0, 4096);
        }
    }

    /* musl/Linux startup needs a full initial stack image:
       argc | argv[] NULL | envp[] NULL | auxv[] AT_NULL, with rsp -> argc.
       Layout below argv strings: [argc][argv ptrs][envp NULL][auxv pairs]. */
    /* 10 auxv pairs: PHDR, PHENT, PHNUM, ENTRY, UID, EUID, GID, EGID, SECURE, NULL */
    uint64_t auxv_size = 10 * 16;
    uint64_t envp_size = 8;  /* single NULL */
    uint64_t stack_frame = 8 + argv_size + envp_size + auxv_size; /* argc + arrays */
    uint32_t total_with_aux = total_stack_needed + (uint32_t)(8 + envp_size + auxv_size);
    total_with_aux = (total_with_aux + 15) & ~15u; /* keep rsp 16-byte aligned for musl movaps */

    if ((uint64_t)total_with_aux >= stack_base) {
        serial_puts("[elf] argv+auxv too large for stack\n");
        return -1;
    }
    /* Recompute base to include auxv frame below argv data */
    argv_ptr = stack_base - total_with_aux;
    if (argv_ptr + total_with_aux >= KERNEL_BASE) {
        serial_puts("[elf] argv placement would cross into kernel space\n");
        return -1;
    }

    /* Remap stack region with enlarged size if needed */
    {
        uint64_t new_start = (argv_ptr & ~0xFFFULL);
        for (uint64_t va = new_start; va < stack_page_start; va += 4096ULL) {
            uint64_t paddr = paging_alloc_frame();
            if (!paddr) { serial_puts("[elf] OOM mapping auxv stack\n"); return -1; }
            if (vmm_map_page((page_table_t*)task->page_table, va, paddr, flags) != 0) {
                if (paging_free_frame(paddr) != 0) {
                    serial_puts("[elf] Failed to release unmapped auxv stack frame\n");
                }
                serial_puts("[elf] vmm_map_page failed for auxv stack\n"); return -1;
            }
            memset((void*)(paddr + KERNEL_BASE), 0, 4096);
        }
        stack_page_start = new_start;
    }

    /* Copy argv strings and pointers to stack */
    uint64_t string_ptr = argv_ptr + stack_frame;  /* strings start after frame */
    uint64_t argc_value = (uint64_t)argc;
    if (copy_to_address_space((page_table_t*)task->page_table, argv_ptr,
                              &argc_value, sizeof(argc_value)) != 0) {
        serial_puts("[elf] Failed to write argc to user stack\n");
        return -1;
    }
    for (int i = 0; i < argc; i++) {
        if (argv[i]) {
            size_t len = strlen(argv[i]) + 1;
            /* Guard the destination size when copying argv strings */
            size_t dest_size = (size_t)(stack_base - string_ptr);
            if (len > dest_size) {
                serial_puts("[elf] argv string too large\n");
                return -1;
            }
            if (copy_to_address_space((page_table_t*)task->page_table,
                                      string_ptr, argv[i], len) != 0) {
                serial_puts("[elf] Failed to copy argv string\n");
                return -1;
            }
            uint64_t arg_value = string_ptr;
            if (copy_to_address_space((page_table_t*)task->page_table,
                                      argv_ptr + 8 + (uint64_t)i * 8,
                                      &arg_value, sizeof(arg_value)) != 0) {
                serial_puts("[elf] Failed to write argv pointer\n");
                return -1;
            }
            string_ptr += len;
        } else {
            uint64_t null_value = 0;
            if (copy_to_address_space((page_table_t*)task->page_table,
                                      argv_ptr + 8 + (uint64_t)i * 8,
                                      &null_value, sizeof(null_value)) != 0) {
                serial_puts("[elf] Failed to write argv null pointer\n");
                return -1;
            }
        }
    }
    uint64_t null_value = 0;
    if (copy_to_address_space((page_table_t*)task->page_table,
                              argv_ptr + 8 + (uint64_t)argc * 8,
                              &null_value, sizeof(null_value)) != 0) {
        serial_puts("[elf] Failed to terminate argv array\n");
        return -1;
    }

    /* envp: empty (single NULL) */
    uint64_t envp_addr = argv_ptr + 8 + argv_size;
    if (copy_to_address_space((page_table_t*)task->page_table, envp_addr,
                              &null_value, sizeof(null_value)) != 0) {
        serial_puts("[elf] Failed to write envp terminator\n");
        return -1;
    }

    /* auxv: minimal Linux-compatible set for musl */
    uint64_t phdr = task->context.r10;
    uint64_t phnum = task->context.r11;
    uint64_t phent = task->context.r12;
    int ai = 0;
    elf_auxv_t auxv[10];
    auxv[ai].a_type = AT_PHDR;  auxv[ai++].a_val = phdr;
    auxv[ai].a_type = AT_PHENT; auxv[ai++].a_val = phent;
    auxv[ai].a_type = AT_PHNUM; auxv[ai++].a_val = phnum;
    auxv[ai].a_type = AT_ENTRY; auxv[ai++].a_val = *entry_out;
    auxv[ai].a_type = AT_UID;   auxv[ai++].a_val = task->uid;
    auxv[ai].a_type = AT_EUID;  auxv[ai++].a_val = task->uid;
    auxv[ai].a_type = AT_GID;   auxv[ai++].a_val = task->gid;
    auxv[ai].a_type = AT_EGID;  auxv[ai++].a_val = task->gid;
    auxv[ai].a_type = AT_SECURE; auxv[ai++].a_val = 0;
    auxv[ai].a_type = AT_NULL;  auxv[ai++].a_val = 0;
    if (copy_to_address_space((page_table_t*)task->page_table,
                              envp_addr + envp_size, auxv, sizeof(auxv)) != 0) {
        serial_puts("[elf] Failed to write auxv\n");
        return -1;
    }

    /* Clear temp carriers */
    task->context.r10 = 0;
    task->context.r11 = 0;
    task->context.r12 = 0;

    /* Set x86-64 System V ABI calling convention for legacy entry point:
       rdi = argc, rsi = &argv (pointer to argv array).
       musl _start ignores registers and reads the stack image at rsp. */
    task_set_args(task, argc, argv_ptr + 8);
    task->context.rsp = argv_ptr;
    task->context.rbp = argv_ptr;
    task->user_stack_top = stack_base;
    task->user_stack_base = stack_page_start;

    serial_printf("[elf] argc/argv/auxv marshaled: argc=%d, rsp=0x%lx, entry=0x%lx\n",
                  argc, argv_ptr, *entry_out);
    return 0;
}
