BITS 64

GLOBAL gdt_load

; gdt_load(gdt_ptr_t* ptr)
;   - Load GDT (64-bit)
;   - Segmentation mostly unused in long mode
gdt_load:
    lgdt [rdi]              ; RDI = first argument (System V AMD64 ABI)
    
    ; Reload data segments (set to 0 in long mode)
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax

    ret

; Mark stack as non-executable
SECTION .note.GNU-stack noalloc noexec nowrite progbits
