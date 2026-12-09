#include <exec/elf.h>
#include <fs/btrfs.h>
#include <fs/vfs.h>
#include <drivers/serial.h>
#include <lib/string.h>

#include <mm/heap.h>
#include <mm/vmm.h>
#include <mm/paging.h>

#define ELF_INITIAL_USER_STACK_SIZE (64ULL * 1024ULL)
#define ELF_USER_ADDRESS_LIMIT 0x0000800000000000ULL

extern uint8_t __kernel_start[];
extern uint8_t __kernel_end[];

/* User ELF mappings share the low identity address range needed while the
 * kernel runs. Never let an image replace any page containing the kernel. */
static int elf_user_segment_range_valid(uint64_t start, uint64_t size) {
    if (start >= ELF_USER_ADDRESS_LIMIT || size > ELF_USER_ADDRESS_LIMIT - start) {
        return 0;
    }
    if (size == 0) return 1;

    uint64_t end = start + size;
    uint64_t page_start = start & ~0xFFFULL;
    uint64_t page_end = (end + 0xFFFULL) & ~0xFFFULL;
    uint64_t kernel_start = (uint64_t)(uintptr_t)__kernel_start & ~0xFFFULL;
    uint64_t kernel_end_raw = (uint64_t)(uintptr_t)__kernel_end;
    uint64_t kernel_end = (kernel_end_raw + 0xFFFULL) & ~0xFFFULL;

    return page_start >= kernel_end || page_end <= kernel_start;
}

/* Check the table as a whole before deriving any per-entry offset. */
static int elf_program_header_table_valid(const elf64_hdr_t* hdr, size_t image_size) {
    if (!hdr || hdr->e_phnum == 0 || hdr->e_phentsize < sizeof(elf64_phdr_t)) {
        return 0;
    }
    if (hdr->e_phoff > image_size) return 0;
    uint64_t remaining = (uint64_t)image_size - hdr->e_phoff;
    return hdr->e_phnum <= remaining / hdr->e_phentsize;
}

/* Read a memfs-backed (/bin or /mem) program into a heap buffer. */
static int elf_read_memfs_image(const char* path, uint8_t** out, size_t* out_size) {
    vfs_stat_t st;
    if (vfs_stat(path, &st) != 0) {
        serial_printf("[elf] Cannot stat %s\n", path);
        return -1;
    }
    if (st.size == 0 || st.size > 16ULL * 1024 * 1024) {
        serial_printf("[elf] Invalid program size for %s\n", path);
        return -1;
    }
    uint8_t* image = (uint8_t*)malloc((size_t)st.size);
    if (!image) {
        serial_puts("[elf] OOM reading program\n");
        return -1;
    }
    int fd = vfs_open(path);
    if (fd < 0) {
        serial_printf("[elf] Cannot open %s\n", path);
        free(image);
        return -1;
    }
    uint32_t total = 0;
    while (total < st.size) {
        int n = vfs_read(fd, image + total, (uint32_t)(st.size - total));
        if (n <= 0) break;
        total += (uint32_t)n;
    }
    vfs_close(fd);
    if (total != st.size) {
        serial_printf("[elf] Short read for %s\n", path);
        free(image);
        return -1;
    }
    *out = image;
    *out_size = (size_t)st.size;
    return 0;
}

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

static int elf_vaddr_file_range(const elf64_hdr_t* hdr, const uint8_t* image,
                                size_t image_size, uint64_t vaddr,
                                uint64_t size, uint64_t* file_offset) {
    for (uint32_t i = 0; i < hdr->e_phnum; i++) {
        const uint8_t* raw = image + hdr->e_phoff +
                             (uint64_t)i * hdr->e_phentsize;
        const elf64_phdr_t* ph = (const elf64_phdr_t*)raw;
        if (ph->p_type != PT_LOAD || vaddr < ph->p_vaddr) continue;
        uint64_t delta = vaddr - ph->p_vaddr;
        if (delta > ph->p_filesz || size > ph->p_filesz - delta) continue;
        if (ph->p_offset > image_size ||
            delta > image_size - ph->p_offset ||
            size > image_size - ph->p_offset - delta) return -1;
        *file_offset = ph->p_offset + delta;
        return 0;
    }
    return -1;
}

typedef struct {
    uint64_t strtab, strsz, symtab, hash;
    uint64_t syment;
    uint64_t rela, relasz, relaent, jmprel, pltrelsz, pltrel;
    uint64_t rel, relsz, textrel;
    uint64_t needed[4];
    uint32_t needed_count;
    uint32_t symbol_count;
} elf_dynamic_info_t;

static int elf_dynamic_info(const elf64_hdr_t* hdr, const uint8_t* image,
                            size_t image_size, elf_dynamic_info_t* out);

static int elf_apply_pie_relative_relocations(const elf64_hdr_t* hdr,
                                               const uint8_t* image,
                                               size_t image_size,
                                               page_table_t* page_table,
                                               uint64_t load_bias) {
    const elf64_phdr_t* dynamic_ph = NULL;
    for (uint32_t i = 0; i < hdr->e_phnum; i++) {
        const elf64_phdr_t* ph = (const elf64_phdr_t*)
            (image + hdr->e_phoff + (uint64_t)i * hdr->e_phentsize);
        if (ph->p_type == PT_DYNAMIC) {
            dynamic_ph = ph;
            break;
        }
    }
    if (!dynamic_ph) return 0;
    if (dynamic_ph->p_filesz < sizeof(elf64_dyn_t) ||
        dynamic_ph->p_filesz > image_size ||
        dynamic_ph->p_offset > image_size - dynamic_ph->p_filesz) {
        serial_puts("[elf] Invalid PT_DYNAMIC bounds\n");
        return -1;
    }

    uint64_t rela_vaddr = 0;
    uint64_t rela_size = 0;
    uint64_t rela_entry = sizeof(elf64_rela_t);
    int terminated = 0;
    const elf64_dyn_t* entries =
        (const elf64_dyn_t*)(image + dynamic_ph->p_offset);
    uint64_t count = dynamic_ph->p_filesz / sizeof(*entries);
    for (uint64_t i = 0; i < count; i++) {
        switch (entries[i].d_tag) {
        case DT_NULL:
            terminated = 1;
            i = count;
            break;
        case DT_RELA: rela_vaddr = entries[i].d_un.d_ptr; break;
        case DT_RELASZ: rela_size = entries[i].d_un.d_val; break;
        case DT_RELAENT: rela_entry = entries[i].d_un.d_val; break;
        default: break;
        }
    }
    if (!terminated) {
        serial_puts("[elf] Unterminated PT_DYNAMIC\n");
        return -1;
    }
    elf_dynamic_info_t dynamic_info;
    if (elf_dynamic_info(hdr, image, image_size, &dynamic_info) != 0) {
        serial_puts("[elf] Invalid dynamic metadata bounds\n");
        return -1;
    }
    if (dynamic_info.needed_count != 0 || dynamic_info.jmprel != 0) {
        serial_puts("[elf] Shared-library dependencies/PLT relocations require ld.so\n");
        return -1;
    }
    if (rela_size == 0) return 0;
    if (rela_entry != sizeof(elf64_rela_t) ||
        rela_size % sizeof(elf64_rela_t) != 0) {
        serial_puts("[elf] Unsupported RELA table format\n");
        return -1;
    }
    uint64_t rela_offset;
    if (elf_vaddr_file_range(hdr, image, image_size, rela_vaddr, rela_size,
                             &rela_offset) != 0) {
        serial_puts("[elf] DT_RELA is outside file-backed PT_LOAD data\n");
        return -1;
    }
    const elf64_rela_t* rela =
        (const elf64_rela_t*)(image + rela_offset);
    for (uint64_t i = 0; i < rela_size / sizeof(*rela); i++) {
        uint32_t type = ELF64_R_TYPE(rela[i].r_info);
        uint32_t symbol = (uint32_t)ELF64_R_SYM(rela[i].r_info);
        if (rela[i].r_offset >= ELF_USER_ADDRESS_LIMIT - load_bias ||
            sizeof(uint64_t) > ELF_USER_ADDRESS_LIMIT -
                (load_bias + rela[i].r_offset)) {
            serial_puts("[elf] Relocation target exceeds user address space\n");
            return -1;
        }
        uint64_t target = load_bias + rela[i].r_offset;
        uint64_t value;
        if (type == R_X86_64_NONE) continue;
        if (type == R_X86_64_RELATIVE && symbol == 0) {
            if (rela[i].r_addend >= 0) {
                uint64_t addend = (uint64_t)rela[i].r_addend;
                if (addend >= ELF_USER_ADDRESS_LIMIT - load_bias) {
                    serial_puts("[elf] Relative relocation value overflows\n");
                    return -1;
                }
                value = load_bias + addend;
            } else {
                uint64_t magnitude = (uint64_t)(-(rela[i].r_addend + 1)) + 1;
                if (magnitude > load_bias) {
                    serial_puts("[elf] Relative relocation value underflows\n");
                    return -1;
                }
                value = load_bias - magnitude;
            }
        } else if (symbol != 0 &&
                   (type == R_X86_64_64 || type == R_X86_64_GLOB_DAT ||
                    type == R_X86_64_JUMP_SLOT)) {
            if (symbol >= dynamic_info.symbol_count ||
                dynamic_info.symtab == 0 ||
                dynamic_info.syment != sizeof(elf64_sym_t)) {
                serial_puts("[elf] Relocation symbol index is invalid\n");
                return -1;
            }
            uint64_t symoff;
            if (elf_vaddr_file_range(hdr, image, image_size,
                    dynamic_info.symtab + (uint64_t)symbol * sizeof(elf64_sym_t),
                    sizeof(elf64_sym_t), &symoff) != 0) {
                serial_puts("[elf] Relocation symbol lies outside file data\n");
                return -1;
            }
            const elf64_sym_t* sym = (const elf64_sym_t*)(image + symoff);
            if (sym->st_shndx == 0 &&
                ELF64_ST_BIND(sym->st_info) == STB_WEAK) {
                value = 0;
            } else if (sym->st_shndx == 0 ||
                       sym->st_value >= ELF_USER_ADDRESS_LIMIT - load_bias) {
                serial_puts("[elf] Undefined dynamic symbol requires a shared library\n");
                return -1;
            } else {
                value = load_bias + sym->st_value;
            }
            if (type == R_X86_64_64) {
                if (rela[i].r_addend >= 0) {
                    uint64_t addend = (uint64_t)rela[i].r_addend;
                    if (addend > UINT64_MAX - value) return -1;
                    value += addend;
                } else {
                    uint64_t magnitude =
                        (uint64_t)(-(rela[i].r_addend + 1)) + 1;
                    if (magnitude > value) return -1;
                    value -= magnitude;
                }
            }
        } else {
            serial_printf("[elf] Unsupported dynamic relocation type=%u sym=%u\n",
                          type, symbol);
            return -1;
        }
        if (copy_to_address_space(page_table, target, &value,
                                  sizeof(value)) != 0) {
            serial_puts("[elf] Relocation target is unmapped\n");
            return -1;
        }
    }
    return 0;
}

typedef struct {
    uint8_t* bytes;
    size_t size;
    uint64_t bias;
    elf64_hdr_t* hdr;
    elf_dynamic_info_t dynamic;
} elf_loaded_library_t;

static int elf_dynamic_info(const elf64_hdr_t* hdr, const uint8_t* image,
                            size_t image_size, elf_dynamic_info_t* out) {
    memset(out, 0, sizeof(*out));
    out->relaent = sizeof(elf64_rela_t);
    out->pltrel = DT_RELA;
    const elf64_phdr_t* dyn_ph = NULL;
    for (uint32_t i = 0; i < hdr->e_phnum; i++) {
        const elf64_phdr_t* ph = (const elf64_phdr_t*)
            (image + hdr->e_phoff + (uint64_t)i * hdr->e_phentsize);
        if (ph->p_type == PT_DYNAMIC) { dyn_ph = ph; break; }
    }
    if (!dyn_ph) return 0;
    if (dyn_ph->p_offset > image_size ||
        dyn_ph->p_filesz > image_size - dyn_ph->p_offset ||
        dyn_ph->p_filesz < sizeof(elf64_dyn_t)) return -1;
    const elf64_dyn_t* d = (const elf64_dyn_t*)(image + dyn_ph->p_offset);
    uint64_t n = dyn_ph->p_filesz / sizeof(*d);
    int ended = 0;
    for (uint64_t i = 0; i < n; i++) {
        if (d[i].d_tag == DT_NULL) { ended = 1; break; }
        switch (d[i].d_tag) {
        case DT_STRTAB: out->strtab = d[i].d_un.d_ptr; break;
        case DT_STRSZ: out->strsz = d[i].d_un.d_val; break;
        case DT_SYMTAB: out->symtab = d[i].d_un.d_ptr; break;
        case DT_SYMENT: out->syment = d[i].d_un.d_val; break;
        case DT_HASH: out->hash = d[i].d_un.d_ptr; break;
        case DT_RELA: out->rela = d[i].d_un.d_ptr; break;
        case DT_RELASZ: out->relasz = d[i].d_un.d_val; break;
        case DT_RELAENT: out->relaent = d[i].d_un.d_val; break;
        case DT_REL: out->rel = d[i].d_un.d_ptr; break;
        case DT_RELSZ: out->relsz = d[i].d_un.d_val; break;
        case DT_TEXTREL: out->textrel = 1; break;
        case DT_JMPREL: out->jmprel = d[i].d_un.d_ptr; break;
        case DT_PLTRELSZ: out->pltrelsz = d[i].d_un.d_val; break;
        case DT_PLTREL: out->pltrel = d[i].d_un.d_val; break;
        case DT_NEEDED:
            if (out->needed_count >= 4) return -1;
            out->needed[out->needed_count++] = d[i].d_un.d_val;
            break;
        default: break;
        }
    }
    if (!ended) return -1;
    uint64_t strtab_offset = 0;
    if (out->strsz && (out->strtab == 0 ||
        elf_vaddr_file_range(hdr, image, image_size, out->strtab,
                             out->strsz, &strtab_offset) != 0)) return -1;
    for (uint32_t i = 0; i < out->needed_count; i++) {
        uint64_t name = out->needed[i];
        if (name >= out->strsz) return -1;
        uint64_t j = name;
        while (j < out->strsz && image[strtab_offset + j] != 0) j++;
        if (j == out->strsz || j == name) return -1;
    }
    if (out->hash &&
        elf_vaddr_file_range(hdr, image, image_size, out->hash, 8, &n) != 0)
        return -1;
    if (out->hash) {
        uint64_t hash_offset;
        if (elf_vaddr_file_range(hdr, image, image_size, out->hash, 8,
                                 &hash_offset) != 0) return -1;
        const uint32_t* hash = (const uint32_t*)(image + hash_offset);
        out->symbol_count = hash[1];
        uint64_t table_bytes = 8ULL +
            4ULL * ((uint64_t)hash[0] + (uint64_t)hash[1]);
        if (table_bytes < 8 ||
            elf_vaddr_file_range(hdr, image, image_size, out->hash,
                                 table_bytes, &n) != 0) return -1;
    }
    if (out->symtab && (out->syment != sizeof(elf64_sym_t) ||
        !out->strtab || !out->strsz)) return -1;
    if (out->rela && (out->relaent != sizeof(elf64_rela_t) ||
        out->relasz % sizeof(elf64_rela_t) != 0 ||
        elf_vaddr_file_range(hdr, image, image_size, out->rela,
                             out->relasz, &n) != 0)) return -1;
    if (out->jmprel && (out->pltrel != DT_RELA ||
        out->pltrelsz % sizeof(elf64_rela_t) != 0 ||
        elf_vaddr_file_range(hdr, image, image_size, out->jmprel,
                             out->pltrelsz, &n) != 0)) return -1;
    /* REL and text relocations are intentionally unsupported: the loader
     * only mutates writable, mapped targets through the checked RELA path. */
    if (out->rel || out->relsz || out->textrel) return -1;
    return 0;
}

/* Minimal ELF loader: parse header, load PT_LOAD segments, set entry point */
int elf_load(const char* path, task_t* task, uint64_t* entry_out) {
    if (!task || !entry_out) {
        return -1;
    }

    /* Programs installed in the in-memory /bin (or /mem) filesystem are
     * loaded from their archive image instead of a Btrfs path. */
    if (vfs_is_memfs_path(path)) {
        uint8_t* image = NULL;
        size_t image_size = 0;
        if (elf_read_memfs_image(path, &image, &image_size) != 0) return -1;
        int rc = elf_load_from_memory(image, image_size, task, entry_out);
        free(image);
        return rc;
    }

    /* Open ELF file and read header */
    btrfs_inode_item_t file_stat;
    if (btrfs_stat(path, &file_stat) != 0 || file_stat.size < sizeof(elf64_hdr_t)) {
        serial_printf("[elf] Cannot stat valid ELF file %s\n", path);
        return -1;
    }
    int fd = btrfs_open(path);
    if (fd < 0) {
        serial_printf("[elf] Cannot open %s\n", path);
        return -1;
    }
    if (btrfs_seek(fd, 0) != 0) {
        serial_printf("[elf] Seek failed for %s\n", path);
        goto fail;
    }
    elf64_hdr_t hdr;
    int ret = btrfs_read(fd, &hdr, sizeof(elf64_hdr_t));
    if (ret < (int)sizeof(elf64_hdr_t)) {
        serial_printf("[elf] Failed to read ELF header from %s\n", path);
        goto fail;
    }

    /* Validate ELF magic */
    if (*(uint32_t*)hdr.e_ident != ELF_MAGIC) {
        serial_printf("[elf] Invalid ELF magic in %s\n", path);
        goto fail;
    }

    /* Check for 64-bit little-endian executable */
    if (hdr.e_ident[4] != ELF_CLASS_64 || hdr.e_ident[5] != ELF_DATA_LE) {
        serial_printf("[elf] ELF must be 64-bit little-endian\n");
        goto fail;
    }

    if (hdr.e_type != ET_EXEC && hdr.e_type != ET_DYN) {
        serial_printf("[elf] ELF must be executable (ET_EXEC) or PIE (ET_DYN), got %d\n",
                      hdr.e_type);
        goto fail;
    }

    if (hdr.e_machine != EM_X86_64) {
        serial_printf("[elf] ELF must be x86-64\n");
        goto fail;
    }

    /* PIE (ET_DYN, e.g. musl static-pie / -pie) loads with a fixed bias.
     * Phase 1: no ASLR, deterministic base for debuggability. */
    uint64_t load_bias = (hdr.e_type == ET_DYN) ? ELF_PIE_BASE : 0;
    if (hdr.e_entry >= ELF_USER_ADDRESS_LIMIT - load_bias) {
        serial_puts("[elf] Entry point is outside user address space\n");
        goto fail;
    }

    if (!hdr.e_phnum || hdr.e_phentsize < sizeof(elf64_phdr_t)) {
        serial_puts("[elf] Invalid program header table bounds or entry size\n");
        goto fail;
    }
    if (hdr.e_phoff > file_stat.size ||
        hdr.e_phnum > (file_stat.size - hdr.e_phoff) / hdr.e_phentsize) {
        serial_puts("[elf] Program header table exceeds file bounds\n");
        goto fail;
    }
    uint64_t entry = hdr.e_entry + load_bias;

    serial_printf("[elf] Loading %s: entry=0x%lx (%s, bias=0x%lx), %d program headers\n",
                  path, entry,
                  hdr.e_type == ET_DYN ? "PIE" : "EXEC",
                  load_bias, hdr.e_phnum);

    /* Ensure task is in user mode with a page table */
    if (task->ring != 3 || !task->page_table) {
        serial_printf("[elf] Task must be in user mode with page table\n");
        goto fail;
    }

    /* Track highest mapped address for brk init + AT_PHDR auxv */
    uint64_t load_end = 0;
    uint64_t phdr_vaddr = 0;
    int entry_is_executable = 0;

    /* Load PT_LOAD segments (plus musl-relevant notes) */
    for (uint32_t i = 0; i < hdr.e_phnum; i++) {
        /* Read program header directly from file */
        uint64_t phdr_off = hdr.e_phoff + (i * hdr.e_phentsize);
        if (btrfs_seek(fd, phdr_off) != 0) {
            serial_printf("[elf] Seek to PHDR failed at off=%lu\n", phdr_off);
            goto fail;
        }
        elf64_phdr_t phdr;
        if (btrfs_read(fd, &phdr, sizeof(elf64_phdr_t)) < (int)sizeof(elf64_phdr_t)) {
            serial_puts("[elf] Failed to read program header\n");
            goto fail;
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
            goto fail;
        }
        if ((phdr.p_flags & 3) == 3) {
            serial_puts("[elf] Rejecting writable+executable segment (W^X)\n");
            goto fail;
        }
        if (phdr.p_filesz > file_stat.size || phdr.p_offset > file_stat.size - phdr.p_filesz ||
            phdr.p_filesz > 0x7FFFFFFFULL) {
            serial_puts("[elf] PT_LOAD file range exceeds file bounds\n");
            goto fail;
        }

        if (phdr.p_vaddr >= ELF_USER_ADDRESS_LIMIT - load_bias) {
            serial_puts("[elf] PT_LOAD address overflows user address space\n");
            goto fail;
        }
        uint64_t seg_vaddr = phdr.p_vaddr + load_bias;
        if (!elf_user_segment_range_valid(seg_vaddr, phdr.p_memsz)) {
            serial_puts("[elf] PT_LOAD range overlaps kernel or leaves user space\n");
            goto fail;
        }
        if ((phdr.p_flags & 1) && phdr.p_memsz != 0 &&
            entry >= seg_vaddr && entry - seg_vaddr < phdr.p_memsz) {
            entry_is_executable = 1;
        }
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
            if (vmm_is_user_accessible((page_table_t*)task->page_table, va)) {
                serial_puts("[elf] PT_LOAD segments overlap an existing user page\n");
                goto fail;
            }
            uint64_t paddr = paging_alloc_frame();
            if (!paddr) { serial_puts("[elf] OOM mapping segment\n"); goto fail; }
            if (vmm_map_page((page_table_t*)task->page_table, va, paddr, flags) != 0) {
                if (paging_free_frame(paddr) != 0) {
                    serial_puts("[elf] Failed to release unmapped segment frame\n");
                }
                serial_puts("[elf] vmm_map_page failed\n"); goto fail;
            }
            memset((void*)(paddr + KERNEL_BASE), 0, 4096);
        }

        /* Load file data */
        if (phdr.p_filesz > 0) {
            if (btrfs_seek(fd, phdr.p_offset) != 0) {
                serial_puts("[elf] Seek to segment offset failed\n"); goto fail;
            }
            uint8_t* seg = (uint8_t*)malloc((size_t)phdr.p_filesz);
            if (!seg) { serial_puts("[elf] OOM for segment buffer\n"); goto fail; }
            int n = btrfs_read(fd, seg, (uint32_t)phdr.p_filesz);
            if (n < (int)phdr.p_filesz) { free(seg); serial_puts("[elf] Segment read short\n"); goto fail; }
            if (copy_to_address_space((page_table_t*)task->page_table,
                                      seg_vaddr, seg, (size_t)phdr.p_filesz) != 0) {
                free(seg);
                serial_puts("[elf] Failed to copy segment into address space\n");
                goto fail;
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

    if (!entry_is_executable) {
        serial_puts("[elf] Entry point is not in an executable PT_LOAD segment\n");
        goto fail;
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

fail:
    btrfs_close_file(fd);
    return -1;
}

/* ============================================================
 * ELF load from memory buffer (for embedded user programs)
 * Same as elf_load() but reads from an in-memory ELF image
 * instead of opening a file via btrfs.
 * ============================================================ */

int elf_load_from_memory(const void* data, size_t size, task_t* task, uint64_t* entry_out) {
    if (!data || !task || !entry_out) {
        goto fail;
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

    if (!elf_program_header_table_valid(hdr, size)) {
        serial_puts("[elf] Invalid program header table bounds or entry size\n");
        return -1;
    }

    /* PIE (ET_DYN) loads with a fixed bias */
    uint64_t load_bias = (hdr->e_type == ET_DYN) ? ELF_PIE_BASE : 0;
    if (hdr->e_entry >= ELF_USER_ADDRESS_LIMIT - load_bias) {
        serial_puts("[elf] Entry point is outside user address space\n");
        return -1;
    }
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
    int entry_is_executable = 0;

    /* Load PT_LOAD segments */
    for (uint32_t i = 0; i < hdr->e_phnum; i++) {
        uint64_t phdr_off = hdr->e_phoff + (i * hdr->e_phentsize);
        if (phdr_off + sizeof(elf64_phdr_t) > size) {
            serial_puts("[elf] Program header beyond buffer\n");
            goto fail;
        }
        const elf64_phdr_t* phdr = (const elf64_phdr_t*)(buf + phdr_off);

        if (phdr->p_type != PT_LOAD) {
            continue; /* Skip PT_INTERP, PT_TLS, PT_GNU_STACK, etc. */
        }

        if (phdr->p_filesz > phdr->p_memsz) {
            serial_puts("[elf] Program header filesz > memsz\n");
            goto fail;
        }
        if ((phdr->p_flags & 3) == 3) {
            serial_puts("[elf] Rejecting writable+executable segment (W^X)\n");
            goto fail;
        }

        if (phdr->p_vaddr >= ELF_USER_ADDRESS_LIMIT - load_bias) {
            serial_puts("[elf] PT_LOAD address overflows user address space\n");
            goto fail;
        }
        uint64_t seg_vaddr = phdr->p_vaddr + load_bias;
        if (!elf_user_segment_range_valid(seg_vaddr, phdr->p_memsz)) {
            serial_puts("[elf] PT_LOAD range overlaps kernel or leaves user space\n");
            goto fail;
        }
        if ((phdr->p_flags & 1) && phdr->p_memsz != 0 &&
            entry >= seg_vaddr && entry - seg_vaddr < phdr->p_memsz) {
            entry_is_executable = 1;
        }
        if (phdr->p_offset > size || phdr->p_filesz > size - phdr->p_offset) {
            serial_puts("[elf] PT_LOAD file range beyond memory image\n");
            return -1;
        }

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
            if (vmm_is_user_accessible((page_table_t*)task->page_table, va)) {
                serial_puts("[elf] PT_LOAD segments overlap an existing user page\n");
                return -1;
            }
            uint64_t paddr = paging_alloc_frame();
            if (!paddr || paddr < 0x100000ULL || paddr >= 0x100000000ULL) {
                if (paddr && paging_free_frame(paddr) != 0) {
                    serial_puts("[elf] Failed to release invalid segment frame\n");
                }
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

    /* Relocate the intentionally supported self-contained ET_DYN subset.
     * Symbol imports and DT_NEEDED libraries are handled by the U1 runtime
     * linker; this kernel bootstrap applies only architecture-relative RELA
     * entries, which are sufficient for no-dependency PIE images. */
    if (elf_apply_pie_relative_relocations(
            hdr, buf, size, (page_table_t*)task->page_table, load_bias) != 0) {
        return -1;
    }

    if (!entry_is_executable) {
        serial_puts("[elf] Entry point is not in an executable PT_LOAD segment\n");
        return -1;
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

fail:
    return -1;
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

/* Map (or clear) the user stack range used for the initial stack image. */
static int elf_map_stack_pages(task_t* task, uint64_t start, uint64_t end) {
    uint64_t flags = PTE_PRESENT | PTE_USER | PTE_WRITE | PAGE_NX;
    page_table_t* pt = (page_table_t*)task->page_table;
    for (uint64_t va = start; va < end; va += 4096ULL) {
        /* This address space is fresh; an existing user page here means the
         * ELF image overlaps its initial stack. Do not erase or reuse it. */
        if (vmm_is_user_accessible(pt, va)) {
            serial_puts("[elf] Argument stack overlaps an existing user page\n");
            return -1;
        }
        uint64_t paddr = paging_alloc_frame();
        if (!paddr) {
            serial_puts("[elf] OOM mapping argument stack\n");
            return -1;
        }
        if (vmm_map_page((page_table_t*)task->page_table, va, paddr, flags) != 0) {
            if (paging_free_frame(paddr) != 0) {
                serial_puts("[elf] Failed to release unmapped argument stack frame\n");
            }
            serial_puts("[elf] vmm_map_page failed for argument stack\n");
            return -1;
        }
        memset((void*)(paddr + KERNEL_BASE), 0, 4096);
    }
    return 0;
}

/* Build the initial user stack image:
 *
 *   rsp -> argc
 *          argv[0..argc-1], NULL
 *          envp[0..envc-1], NULL
 *          auxv pairs, AT_NULL
 *          argv strings, envp strings
 *
 * The legacy entry ABI also receives rdi = argc, rsi = argv, rdx = envp.
 * musl-style _start code ignores the registers and walks the stack image. */
static int elf_setup_stack_args(task_t* task, uint64_t entry, int argc,
                                const char** argv, int envc, const char** envp) {
    if (argc < 0 || envc < 0 || argc > 64 || envc > 64) {
        return -1;
    }

    uint64_t argv_bytes = ((uint64_t)argc + 1) * sizeof(uint64_t);
    uint64_t envp_bytes = ((uint64_t)envc + 1) * sizeof(uint64_t);
    uint64_t strings_size = 0;
    for (int i = 0; i < argc; i++) {
        if (argv && argv[i]) strings_size += strlen(argv[i]) + 1;
    }
    for (int i = 0; i < envc; i++) {
        if (envp && envp[i]) strings_size += strlen(envp[i]) + 1;
    }

    const uint64_t stack_base = 0x7FFF0000ULL;
    const uint64_t auxv_bytes = 10 * 16;
    uint64_t total = 8 + argv_bytes + envp_bytes + auxv_bytes + strings_size;
    total = (total + 15) & ~15ULL; /* keep rsp 16-byte aligned for musl movaps */

    if (total >= stack_base) {
        serial_puts("[elf] argument stack image too large\n");
        return -1;
    }
    uint64_t frame = stack_base - total;
    uint64_t frame_page = frame & ~0xFFFULL;
    uint64_t minimum_stack_page =
        (stack_base - ELF_INITIAL_USER_STACK_SIZE) & ~0xFFFULL;
    /* argv/envp fit near the top, but ordinary functions need more than the
     * single page implied by a small argument vector. Map a useful initial
     * stack reserve so local arrays (for example editor line buffers) do not
     * fall through into the supervisor-only identity map below the stack. */
    if (frame_page > minimum_stack_page) {
        frame_page = minimum_stack_page;
    }
    if (frame_page < 0x100000ULL) {
        serial_puts("[elf] argument stack placement is invalid\n");
        return -1;
    }
    if (elf_map_stack_pages(task, frame_page, stack_base) != 0) {
        return -1;
    }

    uint64_t argv_array = frame + 8;
    uint64_t envp_array = argv_array + argv_bytes;
    uint64_t auxv_addr = envp_array + envp_bytes;
    uint64_t string_ptr = auxv_addr + auxv_bytes;
    page_table_t* pt = (page_table_t*)task->page_table;
    uint64_t null_value = 0;
    uint64_t argc_value = (uint64_t)argc;

    if (copy_to_address_space(pt, frame, &argc_value, sizeof(argc_value)) != 0) {
        serial_puts("[elf] Failed to write argc to user stack\n");
        return -1;
    }

    for (int i = 0; i < argc; i++) {
        uint64_t slot = argv_array + (uint64_t)i * sizeof(uint64_t);
        if (!argv || !argv[i]) {
            if (copy_to_address_space(pt, slot, &null_value, sizeof(null_value)) != 0) {
                serial_puts("[elf] Failed to write argv null pointer\n");
                return -1;
            }
            continue;
        }
        size_t len = strlen(argv[i]) + 1;
        if (string_ptr + len > stack_base) {
            serial_puts("[elf] argv string too large\n");
            return -1;
        }
        if (copy_to_address_space(pt, string_ptr, argv[i], len) != 0) {
            serial_puts("[elf] Failed to copy argv string\n");
            return -1;
        }
        uint64_t value = string_ptr;
        if (copy_to_address_space(pt, slot, &value, sizeof(value)) != 0) {
            serial_puts("[elf] Failed to write argv pointer\n");
            return -1;
        }
        string_ptr += len;
    }
    if (copy_to_address_space(pt, argv_array + (uint64_t)argc * sizeof(uint64_t),
                              &null_value, sizeof(null_value)) != 0) {
        serial_puts("[elf] Failed to terminate argv array\n");
        return -1;
    }

    for (int i = 0; i < envc; i++) {
        uint64_t slot = envp_array + (uint64_t)i * sizeof(uint64_t);
        if (!envp || !envp[i]) {
            if (copy_to_address_space(pt, slot, &null_value, sizeof(null_value)) != 0) {
                serial_puts("[elf] Failed to write envp null pointer\n");
                return -1;
            }
            continue;
        }
        size_t len = strlen(envp[i]) + 1;
        if (string_ptr + len > stack_base) {
            serial_puts("[elf] envp string too large\n");
            return -1;
        }
        if (copy_to_address_space(pt, string_ptr, envp[i], len) != 0) {
            serial_puts("[elf] Failed to copy envp string\n");
            return -1;
        }
        uint64_t value = string_ptr;
        if (copy_to_address_space(pt, slot, &value, sizeof(value)) != 0) {
            serial_puts("[elf] Failed to write envp pointer\n");
            return -1;
        }
        string_ptr += len;
    }
    if (copy_to_address_space(pt, envp_array + (uint64_t)envc * sizeof(uint64_t),
                              &null_value, sizeof(null_value)) != 0) {
        serial_puts("[elf] Failed to terminate envp array\n");
        return -1;
    }

    /* auxv: minimal Linux-compatible set for musl */
    uint64_t phdr = task->context.r10;
    uint64_t phnum = task->context.r11;
    uint64_t phent = task->context.r12;
    int ai = 0;
    elf_auxv_t auxv[10];
    auxv[ai].a_type = AT_PHDR;   auxv[ai++].a_val = phdr;
    auxv[ai].a_type = AT_PHENT;  auxv[ai++].a_val = phent;
    auxv[ai].a_type = AT_PHNUM;  auxv[ai++].a_val = phnum;
    auxv[ai].a_type = AT_ENTRY;  auxv[ai++].a_val = entry;
    auxv[ai].a_type = AT_UID;    auxv[ai++].a_val = task->uid;
    auxv[ai].a_type = AT_EUID;   auxv[ai++].a_val = task->uid;
    auxv[ai].a_type = AT_GID;    auxv[ai++].a_val = task->gid;
    auxv[ai].a_type = AT_EGID;   auxv[ai++].a_val = task->gid;
    auxv[ai].a_type = AT_SECURE; auxv[ai++].a_val = 0;
    auxv[ai].a_type = AT_NULL;   auxv[ai++].a_val = 0;
    if (copy_to_address_space(pt, auxv_addr, auxv, sizeof(auxv)) != 0) {
        serial_puts("[elf] Failed to write auxv\n");
        return -1;
    }

    /* Clear temp carriers */
    task->context.r10 = 0;
    task->context.r11 = 0;
    task->context.r12 = 0;

    /* Legacy register ABI plus the Linux-style stack image. */
    task_set_args(task, argc, argv_array);
    task->context.rdx = envp_array;
    task->context.rsp = frame;
    task->context.rbp = frame;
    task->user_stack_top = stack_base;
    task->user_stack_base = frame_page;

    serial_printf("[elf] argc/argv/envp/auxv marshaled: argc=%d envc=%d rsp=0x%lx entry=0x%lx\n",
                  argc, envc, frame, entry);
    return 0;
}

int elf_load_with_args_env(const char* path, task_t* task, uint64_t* entry_out,
                           int argc, const char** argv, int envc, const char** envp) {
    if (!task || !entry_out || argc < 0 || envc < 0) {
        return -1;
    }
    if (elf_load(path, task, entry_out) != 0) {
        return -1;
    }
    return elf_setup_stack_args(task, *entry_out, argc, argv, envc, envp);
}

int elf_load_with_args(const char* path, task_t* task, uint64_t* entry_out,
                       int argc, const char** argv) {
    return elf_load_with_args_env(path, task, entry_out, argc, argv, 0, NULL);
}
