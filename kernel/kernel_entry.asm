BITS 32
GLOBAL _start
EXTERN kmain

SECTION .text
_start:
    mov esp, 0x009FB00     ; temporary stack
    call kmain
.hang:
    hlt
    jmp .hang