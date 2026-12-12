/*
 * U1 dynamic linking: kernel-side support for PT_INTERP, DT_NEEDED shared
 * objects, and the dlopen/dlsym/dlclose syscall family.
 *
 * The kernel maps shared objects and applies their checked RELA relocations.
 * The interpreter (user_prog/ldso) uses dlopen/dlsym to load DT_NEEDED
 * libraries and relocate the main executable, so relocation policy for the
 * main image stays in user space while all address-space writes remain bounded
 * by this module.
 */

#include <exec/dynlink.h>
#include <exec/elf.h>
#include <fs/vfs.h>
#include <drivers/serial.h>
#include <lib/string.h>
#include <mm/heap.h>
#include <mm/vmm.h>
#include <mm/paging.h>

#define DYN_MAX_OBJECTS   8
#define DYN_MAX_SEGMENTS  6
#define DYN_MAX_NEEDED    4
#define DYN_NAME_MAX      48
#define DYN_PATH_MAX      96
#define DYN_MAX_DEPTH     8
#define DYN_MAX_IMAGE     (16ULL * 1024 * 1024)
#define DYN_USER_LIMIT    0x0000800000000000ULL

#define DYN_PAGE 0x1000ULL

#ifndef PF_X
#define PF_X 1
#define PF_W 2
#define PF_R 4
#endif

typedef struct {
    int has_dynamic;
    uint64_t strtab;
    uint64_t strsz;
    uint64_t symtab;
    uint64_t syment;
    uint64_t rela;
    uint64_t relasz;
    uint64_t relaent;
    uint64_t jmprel;
    uint64_t pltrelsz;
    uint64_t init_array;
    uint64_t init_arraysz;
    uint32_t symbol_count;
    char needed[DYN_MAX_NEEDED][DYN_NAME_MAX];
    int needed_count;
} dyn_info_t;

typedef struct {
    uint64_t start;
    uint64_t end;
    uint64_t mapped_start;
    uint64_t mapped_end;
    int writable;
} dyn_segment_t;

typedef struct {
    int in_use;
    task_t* owner;
    int is_main;
    int is_interp;
    int searchable;
    int saved_searchable;
    int owns_pages;
    int refcount;
    /* Number of DT_NEEDED entries this object successfully loaded. Only those
     * may be dropped again: a later dependency may never have been loaded, or
     * may belong to another object. */
    int loaded_needed;
    char path[DYN_PATH_MAX];
    uint64_t base;
    uint64_t entry;
    dyn_info_t info;
    uint32_t symbol_count;
    elf64_sym_t* symbols;
    char* strings;
    uint64_t strings_size;
    dyn_segment_t segments[DYN_MAX_SEGMENTS];
    int segment_count;
} dyn_object_t;

static dyn_object_t dyn_objects[DYN_MAX_OBJECTS];

static dyn_object_t* dyn_find_path(struct task* task, const char* path);
static int dyn_resolve_path(const char* name, char* out, size_t capacity);
static void dyn_object_free(dyn_object_t* obj);

static int dyn_copy_to(page_table_t* pt, uint64_t dest, const void* src,
                       size_t size) {
    const uint8_t* source = (const uint8_t*)src;
    while (size > 0) {
        uint64_t physical = vmm_get_physical(pt, dest);
        if (!physical) return -1;
        size_t page_offset = (size_t)(dest & 0xFFFULL);
        size_t chunk = DYN_PAGE - page_offset;
        if (chunk > size) chunk = size;
        memcpy((void*)((physical & ~0xFFFULL) + KERNEL_BASE + page_offset),
               source, chunk);
        dest += chunk;
        source += chunk;
        size -= chunk;
    }
    return 0;
}

static int dyn_vaddr_file_range(const elf64_hdr_t* hdr, const uint8_t* image,
                                size_t image_size, uint64_t vaddr,
                                uint64_t size, uint64_t* file_offset) {
    for (uint32_t i = 0; i < hdr->e_phnum; i++) {
        const elf64_phdr_t* ph = (const elf64_phdr_t*)
            (image + hdr->e_phoff + (uint64_t)i * hdr->e_phentsize);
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

static int dyn_parse_dynamic(const elf64_hdr_t* hdr, const uint8_t* image,
                             size_t image_size, dyn_info_t* out) {
    memset(out, 0, sizeof(*out));
    const elf64_phdr_t* dyn_ph = NULL;
    for (uint32_t i = 0; i < hdr->e_phnum; i++) {
        const elf64_phdr_t* ph = (const elf64_phdr_t*)
            (image + hdr->e_phoff + (uint64_t)i * hdr->e_phentsize);
        if (ph->p_type == PT_DYNAMIC) {
            dyn_ph = ph;
            break;
        }
    }
    if (!dyn_ph) return 0;
    if (dyn_ph->p_offset > image_size ||
        dyn_ph->p_filesz > image_size - dyn_ph->p_offset ||
        dyn_ph->p_filesz < sizeof(elf64_dyn_t)) return -1;

    const elf64_dyn_t* dyn = (const elf64_dyn_t*)(image + dyn_ph->p_offset);
    uint64_t count = dyn_ph->p_filesz / sizeof(elf64_dyn_t);
    uint64_t hash = 0;
    uint64_t needed_offsets[DYN_MAX_NEEDED];
    int needed_count = 0;
    int terminated = 0;
    out->relaent = sizeof(elf64_rela_t);
    for (uint64_t i = 0; i < count; i++) {
        if (dyn[i].d_tag == DT_NULL) {
            terminated = 1;
            break;
        }
        switch (dyn[i].d_tag) {
        case DT_STRTAB: out->strtab = dyn[i].d_un.d_ptr; break;
        case DT_STRSZ: out->strsz = dyn[i].d_un.d_val; break;
        case DT_SYMTAB: out->symtab = dyn[i].d_un.d_ptr; break;
        case DT_SYMENT: out->syment = dyn[i].d_un.d_val; break;
        case DT_HASH: hash = dyn[i].d_un.d_ptr; break;
        case DT_RELA: out->rela = dyn[i].d_un.d_ptr; break;
        case DT_RELASZ: out->relasz = dyn[i].d_un.d_val; break;
        case DT_RELAENT: out->relaent = dyn[i].d_un.d_val; break;
        case DT_JMPREL: out->jmprel = dyn[i].d_un.d_ptr; break;
        case DT_PLTRELSZ: out->pltrelsz = dyn[i].d_un.d_val; break;
        case DT_INIT_ARRAY: out->init_array = dyn[i].d_un.d_ptr; break;
        case DT_INIT_ARRAYSZ: out->init_arraysz = dyn[i].d_un.d_val; break;
        case DT_NEEDED:
            if (needed_count >= DYN_MAX_NEEDED) return -1;
            needed_offsets[needed_count++] = dyn[i].d_un.d_val;
            break;
        default: break;
        }
    }
    if (!terminated) return -1;
    out->has_dynamic = 1;

    uint64_t strtab_offset = 0;
    if (out->strsz != 0) {
        if (out->strtab == 0 ||
            dyn_vaddr_file_range(hdr, image, image_size, out->strtab,
                                 out->strsz, &strtab_offset) != 0) return -1;
    }
    for (int i = 0; i < needed_count; i++) {
        uint64_t name = needed_offsets[i];
        if (out->strsz == 0 || name >= out->strsz) return -1;
        uint64_t n = 0;
        while (name + n < out->strsz &&
               image[strtab_offset + name + n] != '\0') n++;
        if (n == 0 || name + n >= out->strsz) return -1;
        if (n >= DYN_NAME_MAX) return -1;
        memcpy(out->needed[i], image + strtab_offset + name, (size_t)n);
        out->needed[i][n] = '\0';
    }
    out->needed_count = needed_count;

    if (hash != 0) {
        uint64_t hash_offset = 0;
        if (dyn_vaddr_file_range(hdr, image, image_size, hash, 8,
                                 &hash_offset) != 0) return -1;
        const uint32_t* header = (const uint32_t*)(image + hash_offset);
        uint64_t table_bytes = 8ULL + 4ULL *
            ((uint64_t)header[0] + (uint64_t)header[1]);
        if (dyn_vaddr_file_range(hdr, image, image_size, hash, table_bytes,
                                 &hash_offset) != 0) return -1;
        out->symbol_count = header[1];
    }

    if (out->symtab != 0) {
        if (out->syment != sizeof(elf64_sym_t) || out->strsz == 0 ||
            out->symbol_count == 0) return -1;
        uint64_t bytes = (uint64_t)out->symbol_count * sizeof(elf64_sym_t);
        uint64_t off = 0;
        if (dyn_vaddr_file_range(hdr, image, image_size, out->symtab, bytes,
                                 &off) != 0) return -1;
    }
    if (out->rela != 0) {
        if (out->relaent != sizeof(elf64_rela_t) ||
            out->relasz % sizeof(elf64_rela_t) != 0) return -1;
        uint64_t off = 0;
        if (dyn_vaddr_file_range(hdr, image, image_size, out->rela,
                                 out->relasz, &off) != 0) return -1;
    }
    if (out->jmprel != 0) {
        if (out->pltrelsz % sizeof(elf64_rela_t) != 0) return -1;
        uint64_t off = 0;
        if (dyn_vaddr_file_range(hdr, image, image_size, out->jmprel,
                                 out->pltrelsz, &off) != 0) return -1;
    }
    if (out->init_array != 0) {
        if (out->init_arraysz % 8 != 0) return -1;
        uint64_t off = 0;
        if (dyn_vaddr_file_range(hdr, image, image_size, out->init_array,
                                 out->init_arraysz, &off) != 0) return -1;
    }
    return 0;
}

static void dyn_object_release_metadata(dyn_object_t* obj) {
    if (obj->symbols) {
        free(obj->symbols);
        obj->symbols = NULL;
    }
    if (obj->strings) {
        free(obj->strings);
        obj->strings = NULL;
    }
    obj->strings_size = 0;
    obj->symbol_count = 0;
}

/* Drop the dependency references this object took while loading. Recursion is
 * bounded by in_use being cleared before this runs, so a dependency cycle
 * cannot loop. */
static void dyn_release_dependencies(dyn_object_t* obj) {
    int count = obj->loaded_needed;
    obj->loaded_needed = 0;
    for (int i = 0; i < count && i < obj->info.needed_count; i++) {
        char path[DYN_PATH_MAX];
        if (dyn_resolve_path(obj->info.needed[i], path, sizeof(path)) != 0)
            continue;
        dyn_object_t* dep = dyn_find_path(obj->owner, path);
        if (!dep || dep == obj) continue;
        if (dep->refcount > 1) {
            dep->refcount--;
        } else {
            dyn_object_free(dep);
        }
    }
}

static void dyn_object_free(dyn_object_t* obj) {
    if (obj->in_use == 0) return;
    /* Clear the slot first: releasing a dependency may recursively free this
     * object through a load cycle. */
    obj->in_use = 0;
    if (obj->owns_pages && obj->owner && obj->owner->page_table) {
        page_table_t* pt = (page_table_t*)obj->owner->page_table;
        for (int i = 0; i < obj->segment_count; i++) {
            dyn_segment_t* seg = &obj->segments[i];
            for (uint64_t v = seg->mapped_start; v < seg->mapped_end;
                 v += DYN_PAGE) {
                if (vmm_is_user_accessible(pt, v)) vmm_unmap_page(pt, v);
            }
        }
    }
    dyn_release_dependencies(obj);
    dyn_object_release_metadata(obj);
    memset(obj, 0, sizeof(*obj));
}

static int dyn_object_copy_tables(dyn_object_t* obj, const elf64_hdr_t* hdr,
                                  const uint8_t* image, size_t image_size) {
    if (obj->info.symtab == 0) return 0;
    uint64_t bytes = (uint64_t)obj->info.symbol_count * sizeof(elf64_sym_t);
    uint64_t sym_off = 0;
    uint64_t str_off = 0;
    if (bytes == 0 ||
        dyn_vaddr_file_range(hdr, image, image_size, obj->info.symtab, bytes,
                             &sym_off) != 0 ||
        obj->info.strsz == 0 ||
        dyn_vaddr_file_range(hdr, image, image_size, obj->info.strtab,
                             obj->info.strsz, &str_off) != 0) {
        return -1;
    }
    if (bytes > 0x400000 || obj->info.strsz > 0x400000) return -1;
    obj->symbols = (elf64_sym_t*)malloc((uint32_t)bytes);
    if (!obj->symbols) return -1;
    memcpy(obj->symbols, image + sym_off, (size_t)bytes);
    obj->symbol_count = obj->info.symbol_count;
    obj->strings = (char*)malloc((uint32_t)obj->info.strsz);
    if (!obj->strings) {
        dyn_object_release_metadata(obj);
        return -1;
    }
    memcpy(obj->strings, image + str_off, (size_t)obj->info.strsz);
    obj->strings_size = obj->info.strsz;
    return 0;
}

static int dyn_object_record_segments(dyn_object_t* obj,
                                      const elf64_hdr_t* hdr,
                                      const uint8_t* image, uint64_t base) {
    obj->segment_count = 0;
    for (uint32_t i = 0; i < hdr->e_phnum; i++) {
        const elf64_phdr_t* ph = (const elf64_phdr_t*)
            (image + hdr->e_phoff + (uint64_t)i * hdr->e_phentsize);
        if (ph->p_type != PT_LOAD || ph->p_memsz == 0) continue;
        if (obj->segment_count >= DYN_MAX_SEGMENTS) return -1;
        dyn_segment_t* seg = &obj->segments[obj->segment_count++];
        seg->start = base + ph->p_vaddr;
        seg->end = seg->start + ph->p_memsz;
        seg->writable = (ph->p_flags & PF_W) != 0;
    }
    return 0;
}

static int dyn_target_writable(const dyn_object_t* obj, uint64_t target) {
    for (int i = 0; i < obj->segment_count; i++) {
        if (!obj->segments[i].writable) continue;
        if (target >= obj->segments[i].start &&
            target + sizeof(uint64_t) <= obj->segments[i].end) return 1;
    }
    return 0;
}

static void* dyn_lookup_in_object(const dyn_object_t* obj, const char* name) {
    if (!obj || !obj->symbols || !obj->strings || !name) return NULL;
    for (uint32_t i = 1; i < obj->symbol_count; i++) {
        const elf64_sym_t* sym = &obj->symbols[i];
        if (sym->st_name == 0 || sym->st_name >= obj->strings_size) continue;
        if (sym->st_shndx == 0) continue;
        uint8_t bind = ELF64_ST_BIND(sym->st_info);
        if (bind == STB_LOCAL) continue;
        uint8_t type = ELF64_ST_TYPE(sym->st_info);
        if (type != STT_FUNC && type != STT_OBJECT && type != STT_NOTYPE)
            continue;
        if (strcmp(obj->strings + sym->st_name, name) == 0) {
            return (void*)(obj->base + sym->st_value);
        }
    }
    return NULL;
}

static void* dyn_lookup(struct task* task, const char* name) {
    if (!task || !name) return NULL;
    /* The main executable is searched first, matching ELF global scope. */
    for (int i = 0; i < DYN_MAX_OBJECTS; i++) {
        dyn_object_t* obj = &dyn_objects[i];
        if (!obj->in_use || obj->owner != task || !obj->searchable) continue;
        if (!obj->is_main) continue;
        void* value = dyn_lookup_in_object(obj, name);
        if (value) return value;
    }
    for (int i = 0; i < DYN_MAX_OBJECTS; i++) {
        dyn_object_t* obj = &dyn_objects[i];
        if (!obj->in_use || obj->owner != task || !obj->searchable) continue;
        if (obj->is_main) continue;
        void* value = dyn_lookup_in_object(obj, name);
        if (value) return value;
    }
    return NULL;
}

static int dyn_apply_rela_table(task_t* task, dyn_object_t* obj,
                                const elf64_rela_t* rela, size_t count,
                                int self_only) {
    page_table_t* pt = (page_table_t*)task->page_table;
    for (size_t i = 0; i < count; i++) {
        uint64_t type = ELF64_R_TYPE(rela[i].r_info);
        uint64_t symbol_index = ELF64_R_SYM(rela[i].r_info);
        if (type == R_X86_64_NONE) continue;
        if (rela[i].r_offset >= DYN_USER_LIMIT - obj->base) {
            serial_puts("[dynlink] relocation offset overflows user space\n");
            return -1;
        }
        uint64_t target = obj->base + rela[i].r_offset;
        if (!dyn_target_writable(obj, target)) {
            serial_printf("[dynlink] relocation target 0x%lx is not writable\n",
                          target);
            return -1;
        }
        uint64_t value = 0;
        if (type == R_X86_64_RELATIVE) {
            if (symbol_index != 0) {
                serial_puts("[dynlink] RELATIVE relocation has a symbol\n");
                return -1;
            }
            if (rela[i].r_addend >= 0) {
                uint64_t addend = (uint64_t)rela[i].r_addend;
                if (addend >= DYN_USER_LIMIT - obj->base) return -1;
                value = obj->base + addend;
            } else {
                uint64_t magnitude = (uint64_t)(-(rela[i].r_addend + 1)) + 1;
                if (magnitude > obj->base) return -1;
                value = obj->base - magnitude;
            }
        } else if (type == R_X86_64_64 || type == R_X86_64_GLOB_DAT ||
                   type == R_X86_64_JUMP_SLOT) {
            if (symbol_index == 0 || symbol_index >= obj->symbol_count ||
                !obj->symbols || !obj->strings) {
                serial_puts("[dynlink] relocation symbol index is invalid\n");
                return -1;
            }
            const elf64_sym_t* sym = &obj->symbols[symbol_index];
            const char* name = NULL;
            if (sym->st_name != 0 && sym->st_name < obj->strings_size) {
                name = obj->strings + sym->st_name;
            }
            void* resolved = NULL;
            int undefined = (sym->st_shndx == 0);
            if (!undefined) {
                resolved = (void*)(obj->base + sym->st_value);
            } else if (name && name[0] != '\0') {
                resolved = self_only ? dyn_lookup_in_object(obj, name)
                                     : dyn_lookup(task, name);
            }
            if (!resolved) {
                if (ELF64_ST_BIND(sym->st_info) == STB_WEAK) {
                    value = 0;
                } else {
                    serial_printf("[dynlink] unresolved symbol: %s\n",
                                  name ? name : "<unnamed>");
                    return -1;
                }
            } else {
                value = (uint64_t)resolved;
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
            }
        } else {
            serial_printf("[dynlink] unsupported relocation type %lu\n", type);
            return -1;
        }
        if (dyn_copy_to(pt, target, &value, sizeof(value)) != 0) {
            serial_puts("[dynlink] relocation target is unmapped\n");
            return -1;
        }
    }
    return 0;
}

static int dyn_apply_relocations(task_t* task, dyn_object_t* obj,
                                 const uint8_t* image, size_t image_size,
                                 const elf64_hdr_t* hdr, int self_only) {
    if (obj->info.rela != 0 && obj->info.relasz != 0) {
        uint64_t off = 0;
        if (dyn_vaddr_file_range(hdr, image, image_size, obj->info.rela,
                                 obj->info.relasz, &off) != 0) return -1;
        if (dyn_apply_rela_table(task, obj,
                (const elf64_rela_t*)(image + off),
                (size_t)(obj->info.relasz / sizeof(elf64_rela_t)),
                self_only) != 0) return -1;
    }
    if (obj->info.jmprel != 0 && obj->info.pltrelsz != 0) {
        uint64_t off = 0;
        if (dyn_vaddr_file_range(hdr, image, image_size, obj->info.jmprel,
                                 obj->info.pltrelsz, &off) != 0) return -1;
        if (dyn_apply_rela_table(task, obj,
                (const elf64_rela_t*)(image + off),
                (size_t)(obj->info.pltrelsz / sizeof(elf64_rela_t)),
                self_only) != 0) return -1;
    }
    return 0;
}

static uint64_t dyn_image_min_page(const elf64_hdr_t* hdr,
                                   const uint8_t* image) {
    uint64_t minimum = UINT64_MAX;
    for (uint32_t i = 0; i < hdr->e_phnum; i++) {
        const elf64_phdr_t* ph = (const elf64_phdr_t*)
            (image + hdr->e_phoff + (uint64_t)i * hdr->e_phentsize);
        if (ph->p_type != PT_LOAD || ph->p_memsz == 0) continue;
        uint64_t start = ph->p_vaddr & ~0xFFFULL;
        if (start < minimum) minimum = start;
    }
    return minimum == UINT64_MAX ? 0 : minimum;
}

static uint64_t dyn_image_span(const elf64_hdr_t* hdr, const uint8_t* image,
                               uint64_t min_page) {
    uint64_t end = 0;
    for (uint32_t i = 0; i < hdr->e_phnum; i++) {
        const elf64_phdr_t* ph = (const elf64_phdr_t*)
            (image + hdr->e_phoff + (uint64_t)i * hdr->e_phentsize);
        if (ph->p_type != PT_LOAD || ph->p_memsz == 0) continue;
        uint64_t seg_end = (ph->p_vaddr + ph->p_memsz + 0xFFFULL) & ~0xFFFULL;
        if (seg_end > end) end = seg_end;
    }
    if (end <= min_page) return 0;
    return end - min_page;
}

static uint64_t dyn_find_gap(task_t* task, uint64_t span) {
    page_table_t* pt = (page_table_t*)task->page_table;
    uint64_t candidate = ELF_LIBRARY_BASE;
    for (int tries = 0; tries < 512; tries++) {
        if (candidate + span >= DYN_USER_LIMIT) break;
        int available = 1;
        for (uint64_t v = candidate; v < candidate + span; v += DYN_PAGE) {
            if (vmm_is_user_accessible(pt, v)) {
                available = 0;
                break;
            }
        }
        if (available) return candidate;
        candidate += 0x200000ULL;
        candidate &= ~0x1FFFFFULL;
    }
    return 0;
}

static int dyn_map_segments(task_t* task, dyn_object_t* obj,
                            const elf64_hdr_t* hdr, const uint8_t* image,
                            size_t image_size) {
    page_table_t* pt = (page_table_t*)task->page_table;
    /* Track installed pages per PT_LOAD segment. The old object-wide span
     * included unmapped gaps between segments and could tear down unrelated
     * mappings in those gaps. */
    obj->owns_pages = 1;
    int segment_index = 0;
    for (uint32_t i = 0; i < hdr->e_phnum; i++) {
        const elf64_phdr_t* ph = (const elf64_phdr_t*)
            (image + hdr->e_phoff + (uint64_t)i * hdr->e_phentsize);
        if (ph->p_type != PT_LOAD || ph->p_memsz == 0) continue;
        if (segment_index >= obj->segment_count) return -1;
        dyn_segment_t* tracked = &obj->segments[segment_index++];
        if (ph->p_filesz > ph->p_memsz) {
            serial_puts("[dynlink] segment filesz exceeds memsz\n");
            return -1;
        }
        if ((ph->p_flags & (PF_W | PF_X)) == (PF_W | PF_X)) {
            serial_puts("[dynlink] rejecting writable+executable segment\n");
            return -1;
        }
        if (ph->p_offset > image_size ||
            ph->p_filesz > image_size - ph->p_offset) {
            serial_puts("[dynlink] segment file range exceeds image\n");
            return -1;
        }
        if (ph->p_vaddr >= DYN_USER_LIMIT - obj->base) {
            serial_puts("[dynlink] segment address overflows user space\n");
            return -1;
        }
        uint64_t seg_vaddr = obj->base + ph->p_vaddr;
        uint64_t vstart = seg_vaddr & ~0xFFFULL;
        uint64_t vend = (seg_vaddr + ph->p_memsz + 0xFFFULL) & ~0xFFFULL;
        if (vstart >= DYN_USER_LIMIT || vend > DYN_USER_LIMIT) {
            serial_puts("[dynlink] segment exceeds user address limit\n");
            return -1;
        }
        uint64_t flags = PTE_PRESENT | PTE_USER;
        if (ph->p_flags & PF_W) flags |= PTE_WRITE;
        if ((ph->p_flags & PF_X) == 0) flags |= PAGE_NX;
        for (uint64_t va = vstart; va < vend; va += DYN_PAGE) {
            if (vmm_is_user_accessible(pt, va)) {
                serial_printf("[dynlink] segment overlaps mapped page 0x%lx\n",
                              va);
                return -1;
            }
            uint64_t paddr = paging_alloc_frame();
            if (!paddr) {
                serial_puts("[dynlink] out of frames mapping segment\n");
                return -1;
            }
            if (vmm_map_page(pt, va, paddr, flags) != 0) {
                if (paging_free_frame(paddr) != 0) {
                    serial_puts("[dynlink] failed to release unmapped frame\n");
                }
                serial_puts("[dynlink] vmm_map_page failed for segment\n");
                return -1;
            }
            memset((void*)(paddr + KERNEL_BASE), 0, (size_t)DYN_PAGE);
            if (tracked->mapped_end == 0) tracked->mapped_start = va;
            tracked->mapped_end = va + DYN_PAGE;
        }
        if (ph->p_filesz > 0 &&
            dyn_copy_to(pt, seg_vaddr, image + ph->p_offset,
                        (size_t)ph->p_filesz) != 0) {
            serial_puts("[dynlink] failed to copy segment data\n");
            return -1;
        }
    }
    return 0;
}

static dyn_object_t* dyn_alloc_object(void) {
    for (int i = 0; i < DYN_MAX_OBJECTS; i++) {
        if (!dyn_objects[i].in_use) {
            memset(&dyn_objects[i], 0, sizeof(dyn_objects[i]));
            dyn_objects[i].in_use = 1;
            return &dyn_objects[i];
        }
    }
    return NULL;
}

static dyn_object_t* dyn_find_path(struct task* task, const char* path) {
    for (int i = 0; i < DYN_MAX_OBJECTS; i++) {
        dyn_object_t* obj = &dyn_objects[i];
        if (obj->in_use && obj->owner == task && obj->searchable &&
            strcmp(obj->path, path) == 0) return obj;
    }
    return NULL;
}

static int dyn_resolve_path(const char* name, char* out, size_t capacity) {
    if (!name || !*name || !out || capacity == 0) return -1;
    if (name[0] == '/') {
        if (strlen(name) >= capacity) return -1;
        strlcpy(out, name, capacity);
        return 0;
    }
    static const char* prefixes[] = { "/bin/", "/lib/", "/mem/" };
    vfs_stat_t st;
    for (unsigned i = 0; i < sizeof(prefixes) / sizeof(prefixes[0]); i++) {
        size_t prefix_len = strlen(prefixes[i]);
        size_t name_len = strlen(name);
        if (prefix_len + name_len >= capacity) continue;
        memcpy(out, prefixes[i], prefix_len);
        memcpy(out + prefix_len, name, name_len + 1);
        if (vfs_stat(out, &st) == 0) return 0;
    }
    return -1;
}

static int dyn_fill_from_image(dyn_object_t* obj, const elf64_hdr_t* hdr,
                               const uint8_t* image, size_t image_size,
                               uint64_t base, const char* path) {
    obj->base = base;
    strlcpy(obj->path, path, sizeof(obj->path));
    if (dyn_parse_dynamic(hdr, image, image_size, &obj->info) != 0) {
        serial_printf("[dynlink] invalid dynamic metadata in %s\n", path);
        return -1;
    }
    if (dyn_object_record_segments(obj, hdr, image, base) != 0) return -1;
    if (dyn_object_copy_tables(obj, hdr, image, image_size) != 0) {
        serial_printf("[dynlink] invalid symbol/string tables in %s\n", path);
        return -1;
    }
    return 0;
}

static dyn_object_t* dyn_load_library(struct task* task, const char* name,
                                      int depth, uint64_t requested_start);

/* Release the dependency references obj took before it failed to finish
 * loading. Keeping the count in the object lets dyn_object_free() do this on
 * every teardown path, including dlclose and task exit. */

static dyn_object_t* dyn_load_library(struct task* task, const char* name,
                                      int depth, uint64_t requested_start) {
    if (!task || !task->page_table || !name || depth > DYN_MAX_DEPTH)
        return NULL;
    char path[DYN_PATH_MAX];
    if (dyn_resolve_path(name, path, sizeof(path)) != 0) {
        serial_printf("[dynlink] library not found: %s\n", name);
        return NULL;
    }
    dyn_object_t* existing = dyn_find_path(task, path);
    if (existing) {
        existing->refcount++;
        return existing;
    }

    uint8_t* image = NULL;
    size_t image_size = 0;
    if (elf_read_image(path, &image, &image_size) != 0) {
        serial_printf("[dynlink] cannot read %s\n", path);
        return NULL;
    }
    if (image_size < sizeof(elf64_hdr_t)) {
        free(image);
        return NULL;
    }
    const elf64_hdr_t* hdr = (const elf64_hdr_t*)image;
    if (*(const uint32_t*)hdr->e_ident != ELF_MAGIC ||
        hdr->e_type != ET_DYN || hdr->e_machine != EM_X86_64 ||
        hdr->e_ident[4] != ELF_CLASS_64 || hdr->e_ident[5] != ELF_DATA_LE ||
        !hdr->e_phnum || hdr->e_phentsize < sizeof(elf64_phdr_t) ||
        hdr->e_phoff > image_size ||
        hdr->e_phnum > (image_size - hdr->e_phoff) / hdr->e_phentsize) {
        serial_printf("[dynlink] invalid shared object: %s\n", path);
        free(image);
        return NULL;
    }

    uint64_t min_page = dyn_image_min_page(hdr, image);
    uint64_t span = dyn_image_span(hdr, image, min_page);
    if (span == 0 || span > 0x4000000ULL) {
        serial_printf("[dynlink] invalid image span: %s\n", path);
        free(image);
        return NULL;
    }
    uint64_t start = requested_start;
    if (start == 0) {
        start = dyn_find_gap(task, span);
        if (start == 0) {
            serial_puts("[dynlink] no free user range for library\n");
            free(image);
            return NULL;
        }
    }
    uint64_t base = start - min_page;

    dyn_object_t* obj = dyn_alloc_object();
    if (!obj) {
        serial_puts("[dynlink] object table full\n");
        free(image);
        return NULL;
    }
    obj->owner = task;
    obj->searchable = 1;
    obj->refcount = 1;
    if (dyn_fill_from_image(obj, hdr, image, image_size, base, path) != 0 ||
        dyn_map_segments(task, obj, hdr, image, image_size) != 0) {
        dyn_object_free(obj);
        free(image);
        return NULL;
    }
    obj->entry = base + hdr->e_entry;

    int loaded_deps = 0;
    for (; loaded_deps < obj->info.needed_count; loaded_deps++) {
        dyn_object_t* dependency =
            dyn_load_library(task, obj->info.needed[loaded_deps], depth + 1, 0);
        if (!dependency) {
            serial_printf("[dynlink] failed dependency %s of %s\n",
                          obj->info.needed[loaded_deps], path);
            dyn_object_free(obj);
            free(image);
            return NULL;
        }
        obj->loaded_needed = loaded_deps + 1;
    }
    if (dyn_apply_relocations(task, obj, image, image_size, hdr, 0) != 0) {
        serial_printf("[dynlink] relocation failed for %s\n", path);
        dyn_object_free(obj);
        free(image);
        return NULL;
    }
    serial_printf("[dynlink] loaded %s at 0x%lx\n", path, base);
    free(image);
    return obj;
}

int dynlink_register_main(struct task* task, uint64_t load_bias,
                          const uint8_t* image, size_t image_size) {
    if (!task || !task->page_table || !image ||
        image_size < sizeof(elf64_hdr_t)) return -1;
    const elf64_hdr_t* hdr = (const elf64_hdr_t*)image;
    dyn_object_t* obj = dyn_alloc_object();
    if (!obj) return -1;
    obj->owner = task;
    obj->is_main = 1;
    obj->searchable = 1;
    obj->refcount = 1;
    if (dyn_fill_from_image(obj, hdr, image, image_size, load_bias,
                            "<main>") != 0) {
        dyn_object_release_metadata(obj);
        memset(obj, 0, sizeof(*obj));
        return -1;
    }
    obj->entry = load_bias + hdr->e_entry;
    /* Only now that the new main object is valid, retire the previous one. A
     * failing replacement must leave the running image's object intact. */
    for (int i = 0; i < DYN_MAX_OBJECTS; i++) {
        if (&dyn_objects[i] == obj) continue;
        if (dyn_objects[i].in_use && dyn_objects[i].owner == task &&
            dyn_objects[i].is_main) {
            dyn_object_release_metadata(&dyn_objects[i]);
            memset(&dyn_objects[i], 0, sizeof(dyn_objects[i]));
        }
    }
    return 0;
}

int dynlink_map_interpreter(struct task* task, const char* path,
                            uint64_t* entry_out, uint64_t* base_out) {
    if (!task || !task->page_table || !path || !entry_out || !base_out)
        return -1;
    char resolved[DYN_PATH_MAX];
    if (dyn_resolve_path(path, resolved, sizeof(resolved)) != 0) {
        serial_printf("[dynlink] interpreter not found: %s\n", path);
        return -1;
    }
    uint8_t* image = NULL;
    size_t image_size = 0;
    if (elf_read_image(resolved, &image, &image_size) != 0) {
        serial_printf("[dynlink] cannot read interpreter %s\n", resolved);
        return -1;
    }
    const elf64_hdr_t* hdr = (const elf64_hdr_t*)image;
    if (image_size < sizeof(elf64_hdr_t) ||
        *(const uint32_t*)hdr->e_ident != ELF_MAGIC ||
        (hdr->e_type != ET_DYN && hdr->e_type != ET_EXEC) ||
        hdr->e_machine != EM_X86_64 ||
        hdr->e_ident[4] != ELF_CLASS_64 || hdr->e_ident[5] != ELF_DATA_LE ||
        !hdr->e_phnum || hdr->e_phentsize < sizeof(elf64_phdr_t) ||
        hdr->e_phoff > image_size ||
        hdr->e_phnum > (image_size - hdr->e_phoff) / hdr->e_phentsize) {
        free(image);
        return -1;
    }

    uint64_t base = 0;
    if (hdr->e_type == ET_DYN) {
        uint64_t min_page = dyn_image_min_page(hdr, image);
        uint64_t span = dyn_image_span(hdr, image, min_page);
        if (span == 0 || span > 0x4000000ULL) {
            free(image);
            return -1;
        }
        base = ELF_INTERP_BASE - min_page;
        page_table_t* pt = (page_table_t*)task->page_table;
        for (uint64_t v = ELF_INTERP_BASE;
             v < ELF_INTERP_BASE + span; v += DYN_PAGE) {
            if (vmm_is_user_accessible(pt, v)) {
                serial_puts("[dynlink] interpreter range is already mapped\n");
                free(image);
                return -1;
            }
        }
    }

    dyn_object_t* obj = dyn_alloc_object();
    if (!obj) {
        free(image);
        return -1;
    }
    obj->owner = task;
    obj->is_interp = 1;
    obj->searchable = 0;
    obj->refcount = 1;
    if (dyn_fill_from_image(obj, hdr, image, image_size, base, resolved) != 0 ||
        dyn_map_segments(task, obj, hdr, image, image_size) != 0) {
        dyn_object_free(obj);
        free(image);
        return -1;
    }
    if (obj->info.needed_count != 0) {
        serial_puts("[dynlink] interpreter must be self-contained\n");
        dyn_object_free(obj);
        free(image);
        return -1;
    }
    if (obj->info.has_dynamic &&
        dyn_apply_relocations(task, obj, image, image_size, hdr, 1) != 0) {
        serial_puts("[dynlink] interpreter relocation failed\n");
        dyn_object_free(obj);
        free(image);
        return -1;
    }
    obj->entry = base + hdr->e_entry;
    *entry_out = obj->entry;
    *base_out = base;
    serial_printf("[dynlink] interpreter %s mapped at 0x%lx entry 0x%lx\n",
                  resolved, base, obj->entry);
    free(image);
    return 0;
}

void dynlink_forget_task(struct task* task) {
    if (!task) return;
    for (int i = 0; i < DYN_MAX_OBJECTS; i++) {
        if (dyn_objects[i].in_use && dyn_objects[i].owner == task) {
            dyn_object_free(&dyn_objects[i]);
        }
    }
}

/* Bitmask of the objects a task currently owns. exec takes this before loading
 * a replacement image so it can tell pre-existing objects (which must survive a
 * rejected exec and be retired after a successful one) from the new image's. */
uint32_t dynlink_snapshot_task(struct task* task) {
    uint32_t mask = 0;
    if (!task) return 0;
    for (int i = 0; i < DYN_MAX_OBJECTS; i++) {
        if (dyn_objects[i].in_use && dyn_objects[i].owner == task) {
            mask |= (uint32_t)1u << i;
        }
    }
    return mask;
}

/* Free the objects captured in a snapshot: the address space they belong to is
 * being replaced, so their pages are unmapped before it is destroyed. */
void dynlink_release_snapshot(struct task* task, uint32_t mask) {
    if (!task) return;
    for (int i = 0; i < DYN_MAX_OBJECTS; i++) {
        if ((mask & ((uint32_t)1u << i)) && dyn_objects[i].in_use &&
            dyn_objects[i].owner == task) {
            dyn_object_free(&dyn_objects[i]);
        }
    }
}

/* Hide the previous generation from symbol resolution while the replacement
 * image loads. Without this, dyn_find_path() would hand the loader an object
 * whose pages live in the address space that is about to be destroyed, and the
 * new image would inherit a dangling dependency. */
void dynlink_isolate_snapshot(struct task* task, uint32_t mask) {
    if (!task) return;
    for (int i = 0; i < DYN_MAX_OBJECTS; i++) {
        if (!(mask & ((uint32_t)1u << i))) continue;
        dyn_object_t* obj = &dyn_objects[i];
        if (!obj->in_use || obj->owner != task) continue;
        obj->saved_searchable = obj->searchable;
        obj->searchable = 0;
    }
}

/* Undo dynlink_isolate_snapshot() after a rejected exec. */
void dynlink_restore_snapshot(struct task* task, uint32_t mask) {
    if (!task) return;
    for (int i = 0; i < DYN_MAX_OBJECTS; i++) {
        if (!(mask & ((uint32_t)1u << i))) continue;
        dyn_object_t* obj = &dyn_objects[i];
        if (!obj->in_use || obj->owner != task) continue;
        obj->searchable = obj->saved_searchable;
    }
}

/* Discard objects created after a snapshot without touching page tables: they
 * live in an address space that failed to load and is about to be destroyed. */
void dynlink_discard_after(struct task* task, uint32_t mask) {
    if (!task) return;
    for (int i = 0; i < DYN_MAX_OBJECTS; i++) {
        if (!dyn_objects[i].in_use || dyn_objects[i].owner != task) continue;
        if (mask & ((uint32_t)1u << i)) continue;
        /* Dependencies loaded by this attempt keep a reference in the doomed
         * image; drop it before the slot is reused. */
        dyn_release_dependencies(&dyn_objects[i]);
        dyn_object_release_metadata(&dyn_objects[i]);
        memset(&dyn_objects[i], 0, sizeof(dyn_objects[i]));
    }
}

void* dynlink_open(struct task* task, const char* name, int flags) {
    (void)flags;
    if (!task || !name || !*name) return NULL;
    dyn_object_t* obj = dyn_load_library(task, name, 0, 0);
    if (!obj) return NULL;
    return (void*)(uintptr_t)((obj - dyn_objects) + 1);
}

void* dynlink_sym(struct task* task, void* handle, const char* name) {
    if (!task || !name || !*name) return NULL;
    uintptr_t token = (uintptr_t)handle;
    if (token == 0) return dyn_lookup(task, name);
    if (token > DYN_MAX_OBJECTS) return NULL;
    dyn_object_t* obj = &dyn_objects[token - 1];
    if (!obj->in_use || obj->owner != task || !obj->searchable) return NULL;
    return dyn_lookup_in_object(obj, name);
}

int dynlink_close(struct task* task, void* handle) {
    if (!task) return -1;
    uintptr_t token = (uintptr_t)handle;
    if (token == 0 || token > DYN_MAX_OBJECTS) return -1;
    dyn_object_t* obj = &dyn_objects[token - 1];
    if (!obj->in_use || obj->owner != task || obj->is_main ||
        obj->is_interp) return -1;
    if (obj->refcount > 1) {
        obj->refcount--;
        return 0;
    }
    dyn_object_free(obj);
    return 0;
}
