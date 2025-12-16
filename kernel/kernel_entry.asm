BITS 64
GLOBAL _start
EXTERN kmain
EXTERN gdt_install
EXTERN idt_install

SECTION .text
_start:
    ; Setup 64-bit stack
    mov rsp, 0x9FB00

    ; Clear segment registers (not used in long mode except FS/GS)
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax

    ; Setup GDT and IDT
    call gdt_install
    call idt_install

    ; Call kernel main
    call kmain

.hang:
    hlt
    jmp .hang

; Mark stack as non-executable
SECTION .note.GNU-stack noalloc noexec nowrite progbits