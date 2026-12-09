#ifndef _ELF_H
#define _ELF_H

#include <stdint.h>
#include <stddef.h>
#include <task.h>

/* Basic ELF header structures */
typedef struct {
    uint8_t e_ident[16];      /* ELF identification */
    uint16_t e_type;          /* Object file type */
    uint16_t e_machine;       /* Machine type (0x3E = x86-64) */
    uint32_t e_version;       /* Object file version */
    uint64_t e_entry;         /* Entry point virtual address */
    uint64_t e_phoff;         /* Program header offset */
    uint64_t e_shoff;         /* Section header offset */
    uint32_t e_flags;         /* Processor-specific flags */
    uint16_t e_ehsize;        /* ELF header size */
    uint16_t e_phentsize;     /* Program header entry size */
    uint16_t e_phnum;         /* Number of program headers */
    uint16_t e_shentsize;     /* Section header entry size */
    uint16_t e_shnum;         /* Number of section headers */
    uint16_t e_shstrndx;      /* Section names string table index */
} elf64_hdr_t;

typedef struct {
    uint32_t p_type;          /* Segment type (1=PT_LOAD, 3=PT_INTERP, 4=PT_NOTE) */
    uint32_t p_flags;         /* Segment flags (1=X, 2=W, 4=R) */
    uint64_t p_offset;        /* File offset */
    uint64_t p_vaddr;         /* Virtual address */
    uint64_t p_paddr;         /* Physical address */
    uint64_t p_filesz;        /* Size in file */
    uint64_t p_memsz;         /* Size in memory */
    uint64_t p_align;         /* Alignment */
} elf64_phdr_t;

#define ELF_MAGIC 0x464c457f  /* 0x7f 'E' 'L' 'F' */
#define ELF_CLASS_64 2
#define ELF_DATA_LE 1
#define ELF_OSABI_UNIX 0
#define ET_EXEC 2
#define ET_DYN 3
#define EM_X86_64 0x3E
#define PT_LOAD 1
#define PT_INTERP 3
#define PT_DYNAMIC 2
#define PT_NOTE 4
#define PT_TLS 7
#define PT_GNU_STACK 0x6474e551

/* musl PIE base for ET_DYN (no ASLR in phase 1: fixed load bias) */
#define ELF_PIE_BASE 0x0000000001000000ULL

/* AUXV types for musl startup (Linux-compatible subset) */
#define AT_NULL 0
#define AT_PHDR 3
#define AT_PHENT 4
#define AT_PHNUM 5
#define AT_BASE 7
#define AT_ENTRY 9
#define AT_UID 11
#define AT_EUID 12
#define AT_GID 13
#define AT_EGID 14
#define AT_SECURE 23

typedef struct { uint64_t a_type; uint64_t a_val; } elf_auxv_t;

/* Dynamic section tags */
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

/* Dynamic section entry */
typedef struct {
    int64_t d_tag;
    union {
        uint64_t d_val;
        uint64_t d_ptr;
    } d_un;
} elf64_dyn_t;

/* Symbol table entry */
typedef struct {
    uint32_t st_name;    /* Symbol name (string table index) */
    uint8_t st_info;     /* Symbol type and binding */
    uint8_t st_other;    /* Symbol visibility */
    uint16_t st_shndx;   /* Section index */
    uint64_t st_value;   /* Symbol value */
    uint64_t st_size;    /* Symbol size */
} elf64_sym_t;

/* Relocation entry with addend (RELA) */
typedef struct {
    uint64_t r_offset;  /* Address of relocation */
    uint64_t r_info;    /* Symbol index and relocation type */
    int64_t r_addend;   /* Addend */
} elf64_rela_t;

/* Relocation entry without addend (REL) */
typedef struct {
    uint64_t r_offset;
    uint64_t r_info;
} elf64_rel_t;

/* Relocation types for x86-64 */
#define R_X86_64_NONE 0
#define R_X86_64_64 1
#define R_X86_64_PC32 2
#define R_X86_64_GOT32 3
#define R_X86_64_PLT32 4
#define R_X86_64_COPY 5
#define R_X86_64_GLOB_DAT 6
#define R_X86_64_JUMP_SLOT 7
#define R_X86_64_RELATIVE 8
#define R_X86_64_GOTPCREL 9
#define R_X86_64_32 10
#define R_X86_64_32S 11
#define R_X86_64_16 12
#define R_X86_64_PC16 13
#define R_X86_64_8 14
#define R_X86_64_PC8 15
#define R_X86_64_DTPMOD64 16
#define R_X86_64_DTPOFF64 17
#define R_X86_64_TPOFF64 18
#define R_X86_64_TLSGD 19
#define R_X86_64_TLSLD 20
#define R_X86_64_TLSDESC 21
#define R_X86_64_TLSIE 22
#define R_X86_64_TLSLE 23

#define ELF64_R_SYM(info) ((info) >> 32)
#define ELF64_R_TYPE(info) ((info) & 0xFFFFFFFF)

/* Symbol binding */
#define STB_LOCAL 0
#define STB_GLOBAL 1
#define STB_WEAK 2

/* Symbol type */
#define STT_NOTYPE 0
#define STT_OBJECT 1
#define STT_FUNC 2
#define STT_SECTION 3
#define STT_FILE 4
#define STT_COMMON 5
#define STT_TLS 6

#define ELF64_ST_BIND(info) ((info) >> 4)
#define ELF64_ST_TYPE(info) ((info) & 0xF)

/* Dynamic linking structures */
typedef struct dynlib dynlib_t;

struct dynlib {
    const char* name;              /* Library name (DT_NEEDED) */
    void* base_addr;               /* Load address */
    uint64_t dyn_addr;             /* .dynamic section address */
    uint64_t dyn_size;             /* .dynamic section size */
    uint64_t strtab;               /* String table address */
    uint64_t strsz;                /* String table size */
    uint64_t symtab;               /* Symbol table address */
    uint64_t syment;               /* Symbol entry size */
    uint64_t rela;                 /* Rela table address */
    uint64_t relasz;               /* Rela table size */
    uint64_t relent;               /* Rela entry size */
    uint64_t jmprel;               /* PLT relocations address */
    uint64_t pltrelsz;             /* PLT relocations size */
    uint64_t pltgot;               /* PLT/GOT address */
    uint64_t init_array;           /* .init_array address */
    uint64_t init_arraysz;         /* .init_array size */
    uint64_t fini_array;           /* .fini_array address */
    uint64_t fini_arraysz;         /* .fini_array size */
    dynlib_t* next;                /* Next library in chain */
};

/* Dynamic linker state */
typedef struct {
    dynlib_t* libraries;           /* Loaded libraries */
    dynlib_t* main_exec;           /* Main executable */
} dynlinker_t;

/* ELF loaders (musl-aware: ET_EXEC + ET_DYN/PIE, PT_TLS/INTERP logging,
 * brk init, Linux-style auxv stack image + legacy rdi/rsi args) */
int elf_load(const char* path, task_t* task, uint64_t* entry_out);
int elf_load_with_args(const char* path, task_t* task, uint64_t* entry_out,
                       int argc, const char** argv);
int elf_load_with_args_env(const char* path, task_t* task, uint64_t* entry_out,
                           int argc, const char** argv, int envc, const char** envp);

/* Load ELF from an in-memory buffer (for embedded user programs). */
int elf_load_from_memory(const void* data, size_t size, task_t* task, uint64_t* entry_out);

/* Parse dynamic section */
int elf_parse_dynamic(const elf64_dyn_t* dyn, dynlib_t* lib);

/* Load shared library (dlopen) */
void* dlopen(const char* filename, int flags);

/* Get symbol address (dlsym) */
void* dlsym(void* handle, const char* symbol);

/* Close shared library (dlclose) */
int dlclose(void* handle);

/* Relocation application */
int elf_apply_relocations(dynlib_t* lib, const elf64_rela_t* rela, size_t count, uint64_t base);

/* Symbol lookup */
void* elf_lookup_symbol(const char* name, dynlib_t* start);

#endif
