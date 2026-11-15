BITS 64

GLOBAL idt_load
GLOBAL isr_stub_table
GLOBAL irq_handlers

GLOBAL idt_load_raw
GLOBAL read_idtr

; idt_load(idt_ptr_t* ptr)
;   - Load IDT (64-bit)
idt_load:
    ; Emit a small COM1 breadcrumb before and after LIDT so we can observe
    ; whether the IDT load executed even if C-level logging is unreliable.
    mov dx, 0x3F8
    mov al, '<'
    out dx, al
    lidt [rdi]              ; RDI = first argument (System V AMD64 ABI)
    mov al, '>'
    out dx, al
    ret

; idt_load_raw(offset (rdi), size (rsi))
; Build a packed 10-byte IDT descriptor on the stack and load it.
idt_load_raw:
    mov dx, 0x3F8
    mov al, '<'
    out dx, al
    sub rsp, 16
    ; store size (word) at [rsp]
    mov word [rsp], si
    ; store 8-byte offset at [rsp+2]
    mov qword [rsp+2], rdi
    lidt [rsp]
    add rsp, 16
    mov al, '>'
    out dx, al
    ret

; read_idtr(dest)
; Store the current IDTR (limit + base) into memory at dest (10 bytes)
read_idtr:
    mov dx, 0x3F8
    mov al, 'r'
    out dx, al
    sidt [rdi]
    ret

; ============================================================
; Interrupt Service Routine (ISR) Stubs (64-bit)
; ============================================================

EXTERN exception_handler
EXTERN irq_breadcrumb

; Macro to create ISR stubs for exceptions with error code
%macro ISR_ERR 1
isr_stub_%1:
    push qword %1           ; interrupt number
    jmp isr_common
%endmacro

; Macro to create ISR stubs for exceptions without error code
%macro ISR_NOERR 1
isr_stub_%1:
    push qword 0            ; fake error code
    push qword %1           ; interrupt number
    jmp isr_common
%endmacro

; Exception 0-7: mostly no error code
ISR_NOERR 0
ISR_NOERR 1
ISR_NOERR 2
ISR_NOERR 3
ISR_NOERR 4
ISR_NOERR 5
ISR_NOERR 6
ISR_NOERR 7

; Exception 8: double fault (has error code, always 0)
ISR_ERR 8

; Exception 9: no error code
ISR_NOERR 9

; Exception 10-14: have error codes
ISR_ERR 10
ISR_ERR 11
ISR_ERR 12
ISR_ERR 13
ISR_ERR 14

; Exception 15-19: no error codes
ISR_NOERR 15
ISR_NOERR 16
ISR_NOERR 17
ISR_NOERR 18
ISR_NOERR 19

; Exceptions 20-31 (reserved, no error code)
%assign i 20
%rep 12
ISR_NOERR i
%assign i i+1
%endrep

; IRQ handlers (32-47, mapped from PIC IRQs 0-15)
; Special-case vector 32 (IRQ0 / PIT) to add a serial breadcrumb before jumping
isr_stub_32:
    push qword 0            ; no error code
    push qword 32           ; interrupt number
    jmp irq_common

%assign i 33
%rep 15
isr_stub_%+i:
    push qword 0            ; no error code
    push qword i            ; interrupt number
    jmp irq_common
%assign i i+1
%endrep

; Fill remaining stubs (48-255) with dummy handlers
%assign i 48
%rep (256 - 48)
isr_stub_%+i:
    push qword 0
    push qword i
    jmp isr_common
%assign i i+1
%endrep

; Common exception handler
isr_common:
    ; Save all registers (64-bit)
    push rax
    push rbx
    push rcx
    push rdx
    push rsi
    push rdi
    push rbp
    push r8
    push r9
    push r10
    push r11
    push r12
    push r13
    push r14
    push r15
    
    ; Get error code and int number from stack
    mov rdi, [rsp + 120]    ; interrupt number (1st arg)
    mov rsi, [rsp + 128]    ; error code (2nd arg)
    
    ; Call C handler: exception_handler(int num, uint64_t err_code)
    call exception_handler
    
    ; Restore registers
    pop r15
    pop r14
    pop r13
    pop r12
    pop r11
    pop r10
    pop r9
    pop r8
    pop rbp
    pop rdi
    pop rsi
    pop rdx
    pop rcx
    pop rbx
    pop rax
    
    ; Clean up error code and interrupt number from stack
    add rsp, 16
    
    iretq

; Common IRQ handler
irq_common:
    ; Save all registers (15 registers = 120 bytes)
    push rax
    push rbx
    push rcx
    push rdx
    push rsi
    push rdi
    push rbp
    push r8
    push r9
    push r10
    push r11
    push r12
    push r13
    push r14
    push r15
    
    ; At this point: 15 pushes = 120 bytes. Stack is 16-byte aligned
    ; because CPU pushes 40 bytes (5 qwords), stub pushes 16 bytes (2 qwords),
    ; 40+16+120 = 176 bytes total from original interrupt entry (176 % 16 = 0).
    
    ; Get IRQ number from stub pushes (at [rsp + 120] and [rsp + 128])
    mov rdi, [rsp + 120]    ; interrupt number = 32 + IRQ
    sub rdi, 32             ; convert to IRQ number (0-15)

    ; Breadcrumb: emit minimal COM1 byte directly (assembly) to observe IRQ
    ; arrival. Stack is 16-byte aligned here, safe for C calls.
    mov dx, 0x3F8
    mov al, 'I'
    out dx, al
    
    ; Call irq_breadcrumb - stack is 16-byte aligned
    mov rsi, rsp            ; pass the saved interrupt frame
    call irq_breadcrumb
    
    ; Call IRQ handler with frame pointer in RDI
    ; Frame pointer = current RSP (points to saved registers)
    mov rdi, [rsp + 120]    ; irq_breadcrumb may clobber caller-saved RDI
    sub rdi, 32             ; convert interrupt vector to IRQ number
    lea rax, [rel irq_handlers]
    mov rax, [rax + rdi * 8]
    test rax, rax           ; check if handler is set
    jz .no_handler
    mov rdi, rsp            ; pass pointer to interrupt frame
    call rax                ; handler returns optional new RSP in RAX

    ; If handler returned a non-zero RSP, switch to it
    test rax, rax
    jz .no_switch
    mov rsp, rax
.no_switch:
.no_handler:
    
    ; Restore registers (reverse order)
    pop r15
    pop r14
    pop r13
    pop r12
    pop r11
    pop r10
    pop r9
    pop r8
    pop rbp
    pop rdi
    pop rsi
    pop rdx
    pop rcx
    pop rbx
    pop rax
    
    ; Clean up stub pushes (fake error code + interrupt number)
    add rsp, 16
    
    iretq

; ============================================================
; Build ISR stub array for IDT
; ============================================================

SECTION .data
isr_stub_table:
%assign i 0
%rep 256
    dq isr_stub_%+i
%assign i i+1
%endrep

; IRQ handler array (initialized to NULL)
irq_handlers:
%assign i 0
%rep 16
    dq 0
%assign i i+1
%endrep

; Mark stack as non-executable
SECTION .note.GNU-stack noalloc noexec nowrite progbits
