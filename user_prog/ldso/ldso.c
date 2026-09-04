/*
 * NovaT_OS Dynamic Linker (ld.so)
 * Minimal dynamic linker for loading shared libraries
 */

#include "libc.h"

/* ELF dynamic section structures (mirroring kernel) */
#define DT_NULL 0
#define DT_NEEDED 1
#define DT_PLTRELSZ 2
#define DT_PLTGOT 3
#define DT_HASH 4
#define DT_STRTAB 5
#define DT_SYMTAB 6
#define DT_RELA 7
#define DT_RELASZ 8
#define DT_RELAENT 9
#define DT_STRSZ 10
#define DT_SYMENT 11
#define DT_INIT 12
#define DT_FINI 13
#define DT_SONAME 14
#define DT_RPATH 15
#define DT_SYMBOLIC 16
#define DT_REL 17
#define DT_RELSZ 18
#define DT_RELENT 19
#define DT_PLTREL 20
#define DT_DEBUG 21
#define DT_TEXTREL 22
#define DT_JMPREL 23
#define DT_BIND_NOW 24
#define DT_INIT_ARRAY 25
#define DT_FINI_ARRAY 26
#define DT_INIT_ARRAYSZ 27
#define DT_FINI_ARRAYSZ 28
#define DT_RUNPATH 29
#define DT_FLAGS 30
#define DT_FLAGS_1 0x6FFFFFFB
#define DT_VERDEF 0x6FFFFFFC
#define DT_VERDEFNUM 0x6FFFFFFD
#define DT_VERNEED 0x6FFFFFFE
#define DT_VERNEEDNUM 0x6FFFFFFF

typedef struct {
    int64_t d_tag;
    union {
        uint64_t d_val;
        uint64_t d_ptr;
    } d_un;
} Elf64_Dyn;

typedef struct {
    uint32_t st_name;
    uint8_t st_info;
    uint8_t st_other;
    uint16_t st_shndx;
    uint64_t st_value;
    uint64_t st_size;
} Elf64_Sym;

typedef struct {
    uint64_t r_offset;
    uint64_t r_info;
    int64_t r_addend;
} Elf64_Rela;

#define R_X86_64_NONE 0
#define R_X86_64_64 1
#define R_X86_64_RELATIVE 8
#define R_X86_64_JUMP_SLOT 7
#define R_X86_64_GLOB_DAT 6
#define R_X86_64_COPY 5

#define ELF64_R_SYM(info) ((info) >> 32)
#define ELF64_R_TYPE(info) ((info) & 0xFFFFFFFF)

#define STB_LOCAL 0
#define STB_GLOBAL 1
#define STB_WEAK 2

#define STT_NOTYPE 0
#define STT_OBJECT 1
#define STT_FUNC 2

#define ELF64_ST_BIND(info) ((info) >> 4)
#define ELF64_ST_TYPE(info) ((info) & 0xF)

/* Program header types */
#define PT_LOAD 1
#define PT_DYNAMIC 2
#define PT_INTERP 3

typedef struct {
    uint32_t p_type;
    uint32_t p_flags;
    uint64_t p_offset;
    uint64_t p_vaddr;
    uint64_t p_paddr;
    uint64_t p_filesz;
    uint64_t p_memsz;
    uint64_t p_align;
} Elf64_Phdr;

/* Loaded library */
typedef struct Library {
    char* name;
    void* base_addr;
    size_t size;
    Elf64_Dyn* dynamic;
    Elf64_Sym* symtab;
    char* strtab;
    Elf64_Rela* rela;
    size_t relasz;
    Elf64_Rela* jmprel;
    size_t pltrelsz;
    uint64_t* got;
    struct Library* next;
} Library;

static Library* loaded_libs = NULL;
static Library* main_exec = NULL;

/* Hash function for symbol lookup (ELF hash) */
static uint32_t elf_hash(const char* name) {
    uint32_t h = 0, g;
    while (*name) {
        h = (h << 4) + *name++;
        g = h & 0xf0000000;
        if (g) h ^= g >> 24;
        h &= ~g;
    }
    return h;
}

/* Find library by name */
static Library* find_library(const char* name) {
    for (Library* lib = loaded_libs; lib; lib = lib->next) {
        if (strcmp(lib->name, name) == 0) return lib;
    }
    return NULL;
}

/* Look up symbol in a library */
static void* lookup_symbol_in_lib(Library* lib, const char* name) {
    if (!lib || !lib->symtab || !lib->strtab) return NULL;
    
    /* Simple linear search */
    size_t max_syms = lib->relasz / sizeof(Elf64_Sym);
    for (size_t i = 1; i < max_syms; i++) {
        Elf64_Sym* s = &lib->symtab[i];
        if (s->st_name == 0) continue;
        if (s->st_name >= lib->relasz) continue;
        if (ELF64_ST_TYPE(s->st_info) != STT_FUNC && 
            ELF64_ST_TYPE(s->st_info) != STT_OBJECT) continue;
        if (ELF64_ST_BIND(s->st_info) == STB_LOCAL) continue;
        
        if (strcmp(lib->strtab + s->st_name, name) == 0) {
            return (void*)((uint64_t)lib->base_addr + s->st_value);
        }
    }
    return NULL;
}

/* Look up symbol in all loaded libraries */
static void* lookup_symbol(const char* name) {
    /* Search main executable first */
    if (main_exec) {
        void* sym = lookup_symbol_in_lib(main_exec, name);
        if (sym) return sym;
    }
    
    /* Then search libraries in load order */
    for (Library* lib = loaded_libs; lib; lib = lib->next) {
        void* sym = lookup_symbol_in_lib(lib, name);
        if (sym) return sym;
    }
    
    return NULL;
}

/* Apply relocations for a library */
static int apply_relocations(Library* lib, Elf64_Rela* rela, size_t count) {
    if (!lib || !rela || count == 0) return 0;
    
    for (size_t i = 0; i < count; i++) {
        Elf64_Rela* r = &rela[i];
        uint32_t type = ELF64_R_TYPE(r->r_info);
        uint32_t sym = ELF64_R_SYM(r->r_info);
        
        uint64_t* where = (uint64_t*)((uint64_t)lib->base_addr + r->r_offset);
        uint64_t sym_val = 0;
        
        if (sym != 0) {
            const char* sym_name = lib->strtab + lib->symtab[sym].st_name;
            void* sym_addr = lookup_symbol(sym_name);
            if (sym_addr) {
                sym_val = (uint64_t)sym_addr;
            }
        }
        
        switch (type) {
            case R_X86_64_NONE:
                break;
            case R_X86_64_64:
                *where = sym_val + r->r_addend;
                break;
            case R_X86_64_RELATIVE:
                *where = (uint64_t)lib->base_addr + r->r_addend;
                break;
            case R_X86_64_JUMP_SLOT:
            case R_X86_64_GLOB_DAT:
                *where = sym_val;
                break;
            case R_X86_64_COPY:
                break;
            default:
                break;
        }
    }
    return 0;
}

/* Parse dynamic section */
static int parse_dynamic(Library* lib, Elf64_Dyn* dyn) {
    if (!dyn) return -1;
    
    for (Elf64_Dyn* d = dyn; d->d_tag != DT_NULL; d++) {
        switch (d->d_tag) {
            case DT_STRTAB:
                lib->strtab = (char*)d->d_un.d_ptr;
                break;
            case DT_STRSZ:
                lib->relasz = d->d_un.d_val; /* Reuse for strsz */
                break;
            case DT_SYMTAB:
                lib->symtab = (Elf64_Sym*)d->d_un.d_ptr;
                break;
            case DT_SYMENT:
                break;
            case DT_RELA:
                lib->rela = (Elf64_Rela*)d->d_un.d_ptr;
                break;
            case DT_RELASZ:
                lib->relasz = d->d_un.d_val;
                break;
            case DT_RELAENT:
                break;
            case DT_JMPREL:
                lib->jmprel = (Elf64_Rela*)d->d_un.d_ptr;
                break;
            case DT_PLTRELSZ:
                lib->pltrelsz = d->d_un.d_val;
                break;
            case DT_PLTGOT:
                lib->got = (uint64_t*)d->d_un.d_ptr;
                break;
            case DT_INIT_ARRAY:
            case DT_FINI_ARRAY:
            case DT_INIT_ARRAYSZ:
            case DT_FINI_ARRAYSZ:
                break;
        }
    }
    return 0;
}

/* Load a shared library */
static Library* load_library(const char* name) {
    /* Check if already loaded */
    Library* existing = find_library(name);
    if (existing) return existing;
    
    int fd = open(name);
    if (fd < 0) {
        /* Try standard paths */
        const char* paths[] = {"/lib/", "/usr/lib/", "/usr/local/lib/", ""};
        char path[256];
        for (int i = 0; paths[i][0]; i++) {
            strcpy(path, paths[i]);
            strcat(path, name);
            fd = open(path);
            if (fd >= 0) break;
        }
    }
    
    if (fd < 0) {
        serial_printf("[ld.so] Cannot open library: %s\n", name);
        return NULL;
    }
    
    /* Read ELF header */
    Elf64_Phdr phdrs[32];
    vfs_stat_t st;
    stat(name, &st);
    uint8_t* file_data = malloc(st.size);
    if (!file_data) {
        close(fd);
        return NULL;
    }
    read(fd, file_data, st.size);
    close(fd);
    
    /* Parse ELF header */
    if (*(uint32_t*)file_data != 0x464c457f) {
        free(file_data);
        return NULL;
    }
    
    /* Find PT_LOAD and PT_DYNAMIC segments */
    void* base = NULL;
    Elf64_Dyn* dynamic = NULL;
    
    /* Simple load: map at fixed address for now */
    base = mmap(NULL, st.size, PROT_READ | PROT_WRITE | PROT_EXEC, 
                MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (base == MAP_FAILED) {
        free(file_data);
        return NULL;
    }
    
    /* Copy file data to mapped memory */
    memcpy(base, file_data, st.size);
    free(file_data);
    
    /* Parse program headers */
    Elf64_Phdr* phdr = (Elf64_Phdr*)((uint64_t)base + ((uint64_t*)base)[2]); /* e_phoff */
    int phnum = ((uint16_t*)base)[30]; /* e_phnum */
    
    for (int i = 0; i < phnum; i++) {
        if (phdr[i].p_type == PT_DYNAMIC) {
            dynamic = (Elf64_Dyn*)((uint64_t)base + phdr[i].p_vaddr);
            break;
        }
    }
    
    /* Create library structure */
    Library* lib = malloc(sizeof(Library));
    if (!lib) {
        munmap(base, st.size);
        return NULL;
    }
    
    lib->name = strdup(name);
    lib->base_addr = base;
    lib->size = st.size;
    lib->dynamic = dynamic;
    lib->next = loaded_libs;
    loaded_libs = lib;
    
    /* Parse dynamic section */
    parse_dynamic(lib, dynamic);
    
    /* Apply relocations */
    if (lib->rela && lib->relasz > 0) {
        apply_relocations(lib, lib->rela, lib->relasz / sizeof(Elf64_Rela));
    }
    if (lib->jmprel && lib->pltrelsz > 0) {
        apply_relocations(lib, lib->jmprel, lib->pltrelsz / sizeof(Elf64_Rela));
    }
    
    serial_printf("[ld.so] Loaded library: %s at %p\n", name, base);
    
    return lib;
}

/* Public API: dlopen */
void* dlopen(const char* filename, int flags) {
    (void)flags;
    Library* lib = load_library(filename);
    return (void*)lib;
}

/* Public API: dlsym */
void* dlsym(void* handle, const char* symbol) {
    if (!handle || !symbol) return NULL;
    
    Library* lib = (Library*)handle;
    return lookup_symbol_in_lib(lib, symbol);
}

/* Public API: dlclose */
int dlclose(void* handle) {
    if (!handle) return -1;
    
    Library* lib = (Library*)handle;
    
    /* Unmap memory */
    if (lib->base_addr) {
        munmap(lib->base_addr, lib->size);
    }
    
    /* Remove from list */
    if (loaded_libs == lib) {
        loaded_libs = lib->next;
    } else {
        for (Library* l = loaded_libs; l; l = l->next) {
            if (l->next == lib) {
                l->next = lib->next;
                break;
            }
        }
    }
    
    if (lib->name) free(lib->name);
    free(lib);
    
    return 0;
}

/* Entry point - called by kernel when PT_INTERP is used */
void _start(void) {
    serial_puts("[ld.so] Dynamic linker starting\n");
    
    /* In a real implementation:
     * 1. Parse auxv from stack
     * 2. Find main executable's dynamic section
     * 3. Load needed libraries (DT_NEEDED)
     * 4. Apply relocations for main executable
     * 5. Call init functions
     * 6. Jump to main executable entry point
     */
    
    serial_puts("[ld.so] Not fully implemented - jumping to main\n");
    
    /* This would normally jump to the main executable */
    /* For now, just exit */
    exit(0);
}