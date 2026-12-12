BITS 64

GLOBAL syscall_entry
GLOBAL kernel_rsp
GLOBAL user_rsp
EXTERN syscall_handler

syscall_entry:
    ; Save user stack pointer
    mov [rel user_rsp], rsp

    ; Switch to kernel stack
    mov rsp, [rel kernel_rsp]

    ; Save all user registers
    push rax
    push rbx
    push rcx    ; RIP to return to (syscall saved next RIP here)
    push rdx
    push rsi
    push rdi
    push rbp
    push r8
    push r9
    push r10
    push r11    ; RFLAGS (syscall saved RFLAGS here)
    push r12
    push r13
    push r14
    push r15

    ; Arguments per x86-64 syscall ABI:
    ; rax = syscall number, rdi = arg1, rsi = arg2, rdx = arg3, r10 = arg4, r8 = arg5, r9 = arg6
    ; C calling convention: rdi = param1, rsi = param2, rdx = param3, rcx = param4, r8 = param5, r9 = param6
    ; Save syscall args (push in reverse order so pops yield arg1..arg6)
    push r9               ; save syscall arg6
    push r8               ; save syscall arg5
    push r10              ; save syscall arg4
    push rdx              ; save syscall arg3
    push rsi              ; save syscall arg2
    push rdi              ; save syscall arg1

    mov rdi, rax          ; syscall number → param1 (syscall_num)
    pop rsi               ; syscall arg1 → param2 (arg1)
    pop rdx               ; syscall arg2 → param3 (arg2)
    pop rcx               ; syscall arg3 → param4 (arg3)
    pop r8                ; syscall arg4 → param5 (arg4)
    pop r9                ; syscall arg5 → param6 (arg5)
    ; The stack now holds arg6 followed by the saved register frame.
    mov rax, [rsp]         ; syscall arg6 (param 7)
    lea r10, [rsp+8]       ; saved_context pointer (param 8)
    mov r12, rsp           ; preserve the argument/frame pointer
    and rsp, -16
    sub rsp, 16            ; room for arg6 + saved_context
    mov [rsp], rax        ; stack param 7 = arg6
    mov [rsp+8], r10      ; stack param 8 = saved_context
    call syscall_handler
    mov rsp, r12
    add rsp, 8             ; skip arg6 and restore the saved-register frame

    ; Preserve the syscall result in the saved RAX slot while restoring registers.
    mov [rsp + 112], rax

    ; Restore user registers in reverse order
    pop r15
    pop r14
    pop r13
    pop r12
    pop r11               ; RFLAGS
    pop r10
    pop r9
    pop r8
    pop rbp
    pop rdi               ; was syscall number
    pop rsi               ; arg1
    pop rdx               ; arg2
    pop rcx               ; RIP (user return address)
    pop rbx
    pop rax               ; was syscall number

    ; Build iretq frame on kernel stack
    ; Stack layout (low to high address) for iretq to user mode:
    ; [RSP+0] = RIP  (popped first)
    ; [RSP+8] = CS   (user code segment 0x1B)
    ; [RSP+16] = RFLAGS
    ; [RSP+24] = RSP (user stack pointer, loaded as new RSP)
    ; [RSP+32] = SS  (user data segment 0x23, popped last)
    ; Push in reverse order: SS, RSP, RFLAGS, CS, RIP
    ; syscall clears IF in RFLAGS (saved in r11), so re-enable interrupts
    or r11, 0x200               ; Enable IF=1 so timer IRQs are recognized
    push qword 0x23             ; SS (user data segment)
    push qword [abs user_rsp]   ; RSP (user stack pointer)
    push r11                    ; RFLAGS (with IF=1)
    push qword 0x1B             ; CS (user code segment)
    push rcx                    ; RIP (user return address)

    ; RSP now points to RIP. Execute iretq to return to user mode.
    iretq

SECTION .data
user_rsp: dq 0
kernel_rsp: dq 0x9FB00      ; Kernel stack from bootloader

SECTION .note.GNU-stack noalloc noexec nowrite progbits
