BITS 64

GLOBAL idt_load
GLOBAL isr_stub_table
GLOBAL irq_handlers

EXTERN exception_dispatch
EXTERN irq_dispatch

; idt_load(idt_ptr_t* ptr)
;   - Load the IDT (64-bit).
idt_load:
    lidt [rdi]              ; RDI = first argument (System V AMD64 ABI)
    ret

; ============================================================
; Interrupt Service Routine (ISR) stubs (64-bit)
;
; Every stub pushes a vector number (and a zero error code when the CPU
; does not supply one), then enters the shared path. The resulting frame
; matches irq_frame_t in task/task.h:
;   [rsp + 120] = vector
;   [rsp + 128] = error code
;   [rsp + 136] = RIP
;   [rsp + 144] = CS
;   [rsp + 152] = RFLAGS
;   [rsp + 160] = RSP  (only pushed by the CPU on a privilege change)
;   [rsp + 168] = SS   (only pushed by the CPU on a privilege change)
; ============================================================

; Vectors whose exceptions push an error code on x86-64. Vector 17 (#AC),
; 21 (#CP), 29 (#VC) and 30 (#SX) also push error codes; treating them as
; error-code exceptions keeps the saved RIP aligned.
%macro ISR_ERR 1
isr_stub_%1:
    push qword %1           ; error code already pushed by the CPU
    jmp isr_common
%endmacro

%macro ISR_NOERR 1
isr_stub_%1:
    push qword 0            ; fake error code
    push qword %1           ; vector number
    jmp isr_common
%endmacro

%macro IRQ_STUB 1
isr_stub_%1:
    push qword 0            ; no error code
    push qword %1           ; vector number
    jmp irq_common
%endmacro

; Exceptions 0-31.
ISR_NOERR 0                 ; #DE divide error
ISR_NOERR 1                 ; #DB debug
ISR_NOERR 2                 ; NMI
ISR_NOERR 3                 ; #BP breakpoint
ISR_NOERR 4                 ; #OF overflow
ISR_NOERR 5                 ; #BR bound range
ISR_NOERR 6                 ; #UD invalid opcode
ISR_NOERR 7                 ; #NM device not available
ISR_ERR   8                 ; #DF double fault
ISR_NOERR 9                 ; coprocessor segment overrun
ISR_ERR   10                ; #TS invalid TSS
ISR_ERR   11                ; #NP segment not present
ISR_ERR   12                ; #SS stack segment
ISR_ERR   13                ; #GP general protection
ISR_ERR   14                ; #PF page fault
ISR_NOERR 15                ; reserved
ISR_NOERR 16                ; #MF x87 floating point
ISR_ERR   17                ; #AC alignment check
ISR_NOERR 18                ; #MC machine check
ISR_NOERR 19                ; #XM SIMD floating point
ISR_ERR   20                ; #VE virtualization (pushes an error code)
ISR_ERR   21                ; #CP control protection
ISR_NOERR 22
ISR_NOERR 23
ISR_NOERR 24
ISR_NOERR 25
ISR_NOERR 26
ISR_NOERR 27
ISR_NOERR 28
ISR_ERR   29                ; #VC VMM communication
ISR_ERR   30                ; #SX security exception
ISR_NOERR 31                ; reserved

; PIC IRQs 32-47.
%assign i 32
%rep 16
IRQ_STUB i
%assign i i+1
%endrep

; Local APIC timer vector (0xF0) and the LAPIC spurious vector (0xFF).
IRQ_STUB 240
IRQ_STUB 255

; Vectors 48-239 and 241-254 are unused; route them through the exception
; path so an unexpected vector produces a diagnostic instead of a fault.
%assign i 48
%rep (240 - 48)
ISR_NOERR i
%assign i i+1
%endrep

%assign i 241
%rep (255 - 241)
ISR_NOERR i
%assign i i+1
%endrep

; ------------------------------------------------------------------
; Shared exception path.
;
; The frame pointer is passed to C in RDI. RSP is aligned to the SysV
; requirement before the call, then restored from RBX (which is already
; saved in the frame) so the frame layout is unchanged.
; ------------------------------------------------------------------
isr_common:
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

    mov rdi, rsp            ; irq_frame_t*
    mov rbx, rsp            ; remember the frame base
    and rsp, -16            ; SysV call alignment
    call exception_dispatch
    mov rsp, rbx            ; restore the frame base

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

    add rsp, 16             ; discard vector and error code
    iretq

; ------------------------------------------------------------------
; Shared hardware-interrupt path.
;
; irq_dispatch() returns 0 to resume the interrupted context, or a new
; stack pointer (a fully built irq_frame_t) when the scheduler switched
; tasks.
; ------------------------------------------------------------------
irq_common:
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

    mov rdi, rsp            ; irq_frame_t*
    mov rbx, rsp            ; remember the frame base
    and rsp, -16            ; SysV call alignment
    call irq_dispatch
    mov rsp, rbx            ; restore unless the scheduler switched stacks

    test rax, rax
    jz .no_switch
    mov rsp, rax
.no_switch:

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

    add rsp, 16             ; discard vector and fake error code
    iretq

; ============================================================
; Build ISR stub array for the IDT
; ============================================================

SECTION .data
isr_stub_table:
%assign i 0
%rep 256
    dq isr_stub_%+i
%assign i i+1
%endrep

; IRQ handler array (initialized to NULL; idt_init() installs a default).
irq_handlers:
%assign i 0
%rep 16
    dq 0
%assign i i+1
%endrep

; Mark stack as non-executable
SECTION .note.GNU-stack noalloc noexec nowrite progbits
