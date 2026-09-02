BITS 64

GLOBAL syscall_entry
EXTERN syscall_handler

syscall_entry:
    ; Save user stack
    mov [rel user_rsp], rsp
    
    ; Switch to kernel stack
    mov rsp, [rel kernel_rsp]
    
    ; Save user registers
    push rcx    ; RIP to return to
    push r11    ; RFLAGS
    push rbp
    push rbx
    push r12
    push r13
    push r14
    push r15
    
    ; Arguments already in: rsi (arg1), rdx (arg2), r10 (arg3), r8 (arg5), r9 (arg6)
    ; Move syscall number (rax) to rdi (1st C argument) and arg3 (rdx) to rcx (4th C argument)
    mov rdi, rax
    mov rcx, r10

    ; Call C handler: syscall_handler(rdi, rsi, rdx, rcx, r8, r9)
    call syscall_handler
    
    ; Result in RAX
    ; Restore user registers
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
    pop rbp
    pop r11
    pop rcx
    
    ; Restore user stack
    mov rsp, [rel user_rsp]
    
    ; Return to user mode (sysret instruction)
    o64 sysret

SECTION .data
user_rsp: dq 0
kernel_rsp: dq 0x9FB00  ; Use kernel stack from bootloader

; Mark stack as non-executable
SECTION .note.GNU-stack noalloc noexec nowrite progbits

SECTION .text
