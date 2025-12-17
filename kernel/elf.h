#ifndef _ELF_H
#define _ELF_H

#include <stdint.h>
#include "task.h"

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
#define EM_X86_64 0x3E
#define PT_LOAD 1

/* ELF loader API */
int elf_load(const char* path, task_t* task, uint64_t* entry_out);

/* ELF loader with argc/argv */
int elf_load_with_args(const char* path, task_t* task, uint64_t* entry_out, 
                        int argc, const char** argv);

#endif
