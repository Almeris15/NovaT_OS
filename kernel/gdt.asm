BITS 64

GLOBAL gdt_load

; gdt_load(gdt_ptr_t* ptr)
;   - Load GDT (64-bit)
;   - Reload all segment registers including CS
gdt_load:
    lgdt [rdi]              ; RDI = first argument (System V AMD64 ABI)
    
    ; Reload code segment (CS) by doing a far return
    ; Push new CS selector (0x08 = code segment at offset 1 in GDT)
    push 0x08
    ; Push return address
    lea rax, [rel .reload_cs]
    push rax
    ; Far return: pops RIP and CS from stack
    retfq
    
.reload_cs:
    ; Now reload data segments (set to 0x10 = data segment at offset 2 in GDT)
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax

    ret

; Mark stack as non-executable
SECTION .note.GNU-stack noalloc noexec nowrite progbits
