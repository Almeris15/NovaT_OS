/*
 * NovaT_OS U1 runtime linker (PT_INTERP target).
 *
 * The kernel maps the main PIE and this interpreter, applies the
 * interpreter's own R_X86_64_RELATIVE relocations, and passes three values in
 * the auxiliary vector:
 *   AT_PHDR             runtime address of the main executable's phdrs
 *   AT_PHNUM/AT_PHENT   phdr count and entry size
 *   AT_BASE             interpreter load bias
 *   AT_ENTRY            main executable entry point
 *   AT_NOVAT_MAIN_BASE  main executable ET_DYN load bias
 *
 * This program loads the main executable's DT_NEEDED objects through the
 * kernel dlopen syscall, relocates the main executable (RELATIVE/64/GLOB_DAT/
 * JUMP_SLOT), runs its init functions, and jumps to its entry with the original
 * process stack. No libc is linked; only the syscall ABI is used.
 */

#include <stdint.h>
#include <stddef.h>

#define SYS_EXIT  0
#define SYS_WRITE 1
#define SYS_DLOPEN 24
#define SYS_DLSYM  25

#define AT_PHDR 3
#define AT_PHENT 4
#define AT_PHNUM 5
#define AT_ENTRY 9
#define AT_NOVAT_MAIN_BASE 0x20240001ULL

#define PT_LOAD    1
#define PT_DYNAMIC 2

#define DT_NULL        0
#define DT_NEEDED      1
#define DT_HASH        4
#define DT_STRTAB      5
#define DT_SYMTAB      6
#define DT_RELA        7
#define DT_RELASZ      8
#define DT_RELAENT     9
#define DT_STRSZ       10
#define DT_SYMENT      11
#define DT_INIT        12
#define DT_JMPREL      23
#define DT_PLTRELSZ    2
#define DT_INIT_ARRAY  25
#define DT_INIT_ARRAYSZ 27

#define R_X86_64_NONE      0
#define R_X86_64_64        1
#define R_X86_64_GLOB_DAT  6
#define R_X86_64_JUMP_SLOT 7
#define R_X86_64_RELATIVE  8

#define STB_LOCAL 0
#define STB_WEAK  2

#define RTLD_NOW 2
#define MAX_NEEDED 8

typedef struct {
    uint32_t p_type;
    uint32_t p_flags;
    uint64_t p_offset;
    uint64_t p_vaddr;
    uint64_t p_paddr;
    uint64_t p_filesz;
    uint64_t p_memsz;
    uint64_t p_align;
} elf64_phdr_t;

typedef struct {
    int64_t d_tag;
    union {
        uint64_t d_val;
        uint64_t d_ptr;
    } d_un;
} elf64_dyn_t;

typedef struct {
    uint32_t st_name;
    uint8_t st_info;
    uint8_t st_other;
    uint16_t st_shndx;
    uint64_t st_value;
    uint64_t st_size;
} elf64_sym_t;

typedef struct {
    uint64_t r_offset;
    uint64_t r_info;
    int64_t r_addend;
} elf64_rela_t;

typedef struct {
    uint64_t a_type;
    uint64_t a_val;
} auxv_t;

uint64_t ldso_stack;

static long sys2(long number, long a1, long a2) {
    long result;
    __asm__ __volatile__("syscall"
                         : "=a"(result)
                         : "a"(number), "D"(a1), "S"(a2)
                         : "rcx", "r11", "memory");
    return result;
}

static long sys3(long number, long a1, long a2, long a3) {
    long result;
    __asm__ __volatile__("syscall"
                         : "=a"(result)
                         : "a"(number), "D"(a1), "S"(a2), "d"(a3)
                         : "rcx", "r11", "memory");
    return result;
}

static unsigned long text_len(const char* text) {
    unsigned long length = 0;
    while (text[length]) length++;
    return length;
}

static __attribute__((noreturn)) void ldso_fail(const char* text) {
    sys3(SYS_WRITE, 2, (long)text, (long)text_len(text));
    sys2(SYS_EXIT, 127, 0);
    for (;;) __asm__ __volatile__("hlt");
}

static void ldso_log(const char* text) {
    sys3(SYS_WRITE, 1, (long)text, (long)text_len(text));
}

static const char* dyn_name(const char* strtab, uint64_t strsz,
                            uint64_t offset) {
    if (!strtab || offset >= strsz) return NULL;
    const char* name = strtab + offset;
    for (uint64_t i = offset; i < strsz; i++) {
        if (strtab[i] == '\0') return name;
    }
    return NULL;
}

static void relocate_main(uint64_t bias, elf64_sym_t* symtab,
                          uint64_t symbol_count, char* strtab,
                          uint64_t strsz, elf64_rela_t* rela, uint64_t relasz,
                          elf64_rela_t* jmprel, uint64_t pltrelsz) {
    for (int table = 0; table < 2; table++) {
        elf64_rela_t* entries = table == 0 ? rela : jmprel;
        uint64_t bytes = table == 0 ? relasz : pltrelsz;
        if (!entries || bytes == 0) continue;
        if (bytes % sizeof(elf64_rela_t) != 0) ldso_fail("[ld.so] bad RELA size\n");
        uint64_t count = bytes / sizeof(elf64_rela_t);
        for (uint64_t i = 0; i < count; i++) {
            uint64_t type = entries[i].r_info & 0xFFFFFFFFULL;
            uint64_t symidx = entries[i].r_info >> 32;
            uint64_t* where = (uint64_t*)(bias + entries[i].r_offset);
            uint64_t value = 0;
            if (type == R_X86_64_NONE) continue;
            if (type == R_X86_64_RELATIVE) {
                value = bias + (uint64_t)entries[i].r_addend;
            } else if (type == R_X86_64_64 || type == R_X86_64_GLOB_DAT ||
                       type == R_X86_64_JUMP_SLOT) {
                if (symidx != 0) {
                    if (!symtab || symidx >= symbol_count) {
                        ldso_fail("[ld.so] bad symbol index\n");
                    }
                    elf64_sym_t* sym = &symtab[symidx];
                    if (sym->st_shndx == 0) {
                        const char* name = dyn_name(strtab, strsz, sym->st_name);
                        if (!name) ldso_fail("[ld.so] bad symbol name\n");
                        long resolved = sys2(SYS_DLSYM, 0, (long)name);
                        if (resolved == 0) {
                            if ((sym->st_info >> 4) != STB_WEAK)
                                ldso_fail("[ld.so] unresolved symbol\n");
                            value = 0;
                        } else {
                            value = (uint64_t)resolved;
                        }
                    } else {
                        value = bias + sym->st_value;
                    }
                }
                if (type == R_X86_64_64)
                    value += (uint64_t)entries[i].r_addend;
            } else {
                ldso_fail("[ld.so] unsupported relocation\n");
            }
            *where = value;
        }
    }
}

__attribute__((noreturn)) void ldso_main(void) {
    uint64_t* sp = (uint64_t*)ldso_stack;
    uint64_t argc = sp[0];
    uint64_t* argv = &sp[1];
    uint64_t* envp = argv + argc + 1;
    while (*envp) envp++;
    auxv_t* auxv = (auxv_t*)(envp + 1);

    uint64_t phdr_addr = 0;
    uint64_t phnum = 0;
    uint64_t phent = 0;
    uint64_t main_entry = 0;
    uint64_t main_bias = 0;
    for (auxv_t* a = auxv; a->a_type != 0; a++) {
        switch (a->a_type) {
        case AT_PHDR: phdr_addr = a->a_val; break;
        case AT_PHNUM: phnum = a->a_val; break;
        case AT_PHENT: phent = a->a_val; break;
        case AT_ENTRY: main_entry = a->a_val; break;
        case AT_NOVAT_MAIN_BASE: main_bias = a->a_val; break;
        default: break;
        }
    }
    if (!phdr_addr || !phnum || phent < sizeof(elf64_phdr_t) ||
        !main_entry || !main_bias) {
        ldso_fail("[ld.so] missing auxv metadata\n");
    }

    elf64_phdr_t* phdr = (elf64_phdr_t*)phdr_addr;
    elf64_dyn_t* dynamic = NULL;
    for (uint64_t i = 0; i < phnum; i++) {
        elf64_phdr_t* ph = (elf64_phdr_t*)((uint8_t*)phdr + i * phent);
        if (ph->p_type == PT_DYNAMIC) {
            dynamic = (elf64_dyn_t*)(main_bias + ph->p_vaddr);
            break;
        }
    }
    if (!dynamic) ldso_fail("[ld.so] main has no PT_DYNAMIC\n");

    elf64_sym_t* symtab = NULL;
    uint64_t symbol_count = 0;
    char* strtab = NULL;
    uint64_t strsz = 0;
    elf64_rela_t* rela = NULL;
    uint64_t relasz = 0;
    elf64_rela_t* jmprel = NULL;
    uint64_t pltrelsz = 0;
    uint64_t init_fn = 0;
    uint64_t init_array = 0;
    uint64_t init_arraysz = 0;
    uint64_t needed[MAX_NEEDED];
    int needed_count = 0;

    for (elf64_dyn_t* d = dynamic; d->d_tag != DT_NULL; d++) {
        switch (d->d_tag) {
        case DT_NEEDED:
            if (needed_count >= MAX_NEEDED)
                ldso_fail("[ld.so] too many DT_NEEDED entries\n");
            needed[needed_count++] = d->d_un.d_val;
            break;
        case DT_STRTAB: strtab = (char*)(main_bias + d->d_un.d_ptr); break;
        case DT_STRSZ: strsz = d->d_un.d_val; break;
        case DT_HASH:
        {
            uint32_t* hash = (uint32_t*)(main_bias + d->d_un.d_ptr);
            symbol_count = hash[1];
            break;
        }
        case DT_SYMTAB: symtab = (elf64_sym_t*)(main_bias + d->d_un.d_ptr); break;
        case DT_RELA: rela = (elf64_rela_t*)(main_bias + d->d_un.d_ptr); break;
        case DT_RELASZ: relasz = d->d_un.d_val; break;
        case DT_JMPREL: jmprel = (elf64_rela_t*)(main_bias + d->d_un.d_ptr); break;
        case DT_PLTRELSZ: pltrelsz = d->d_un.d_val; break;
        case DT_INIT: init_fn = main_bias + d->d_un.d_ptr; break;
        case DT_INIT_ARRAY: init_array = main_bias + d->d_un.d_ptr; break;
        case DT_INIT_ARRAYSZ: init_arraysz = d->d_un.d_val; break;
        default: break;
        }
    }

    for (int i = 0; i < needed_count; i++) {
        const char* name = dyn_name(strtab, strsz, needed[i]);
        if (!name) ldso_fail("[ld.so] bad DT_NEEDED name\n");
        long handle = sys2(SYS_DLOPEN, (long)name, RTLD_NOW);
        if (handle <= 0) ldso_fail("[ld.so] DT_NEEDED load failed\n");
    }

    relocate_main(main_bias, symtab, symbol_count, strtab, strsz, rela,
                  relasz, jmprel, pltrelsz);

    if (init_fn) {
        void (*fn)(void) = (void (*)(void))init_fn;
        fn();
    }
    if (init_array && init_arraysz >= sizeof(uint64_t)) {
        uint64_t count = init_arraysz / sizeof(uint64_t);
        uint64_t* array = (uint64_t*)init_array;
        for (uint64_t i = 0; i < count; i++) {
            if (!array[i]) continue;
            void (*fn)(void) = (void (*)(void))array[i];
            fn();
        }
    }

    ldso_log("[ld.so] linked\n");
    /* Enter the main image with the process's original startup ABI intact:
     * rsp points at argc (stack-walking startup code works) and rdi/rsi/rdx
     * carry argc/argv/envp, which is the register ABI this kernel documents
     * and user_prog/libc's _start expects. The values are read from memory so
     * the compiler cannot alias them onto the registers being loaded. */
    {
        uint64_t jump_args[3];
        jump_args[0] = argc;
        jump_args[1] = (uint64_t)argv;
        jump_args[2] = (uint64_t)envp;
        __asm__ __volatile__(
            "mov %0, %%rsp\n\t"
            "mov 0(%2), %%rdi\n\t"
            "mov 8(%2), %%rsi\n\t"
            "mov 16(%2), %%rdx\n\t"
            "xor %%rbp, %%rbp\n\t"
            "jmp *%1\n\t"
            :
            : "r"(ldso_stack), "r"(main_entry), "r"(jump_args)
            : "memory", "rdi", "rsi", "rdx");
    }
    for (;;) __asm__ __volatile__("hlt");
}

__asm__(
    ".global _start\n"
    ".type _start,@function\n"
    "_start:\n"
    "mov %rsp, ldso_stack(%rip)\n"
    "andq $-16, %rsp\n"
    "call ldso_main\n"
    "1:\n"
    "hlt\n"
    "jmp 1b\n"
    ".size _start, .-_start\n");
