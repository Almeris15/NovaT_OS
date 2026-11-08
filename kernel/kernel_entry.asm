BITS 64
GLOBAL _start
EXTERN kmain_init
EXTERN __bss_start
EXTERN __bss_end

SECTION .text
    dd 0x41564F4E
    dd 1

_start:
    ; Quiet boot: minimal serial marker to confirm kernel entry
    mov dx, 0x3F8
    mov al, 'K'
    out dx, al
    mov al, 13
    out dx, al
    mov al, 10
    out dx, al
    mov r15, rdi
    ; Disable interrupts during early setup
    cli
    
    ; Setup 64-bit stack (RSP) to our kernel stack top
    lea rsp, [rel kernel_stack_top]
    sub rsp, 8

    ; Install our own GDT + TSS (for IST on #DF) first
    call setup_gdt_tss

    ; Clear zero-initialized globals before entering C.
    cld
    lea rdi, [rel __bss_start]
    lea rcx, [rel __bss_end]
    sub rcx, rdi
    xor eax, eax
    rep stosb

    ; Don't setup IDT here - let C code do it with interrupts disabled
    ; call setup_idt
    
    ; Enable SSE/SSE2 for compiler-generated XMM ops
    mov rax, cr0
    and rax, ~0x4           ; clear EM
    or rax, 0x2             ; set MP
    mov cr0, rax
    mov rax, cr4
    or rax, (1 << 9) | (1 << 10)  ; OSFXSR | OSXMMEXCPT
    mov cr4, rax
    
    ; Now safe to call C functions
    mov rdi, r15
    call kmain_init
    
    ; If kmain_init returns, halt forever
    jmp _start.hang

_start.hang:
    hlt
    jmp _start.hang

; ============================================
; Setup 64-bit GDT + TSS with IST for #DF
; ============================================
; GDT layout (selectors):
; 0x00: null
; 0x08: kernel code
; 0x10: kernel data
; 0x18: TSS (64-bit, 16-byte descriptor)

align 16
gdt64:
    dq 0x0000000000000000              ; null
    dq 0x00AF9A000000FFFF              ; code: base=0, limit=0xFFFF, G=1, L=1, P=1, DPL=0, type=0xA
    dq 0x00AF92000000FFFF              ; data: base=0, limit=0xFFFF, G=1, P=1, DPL=0, type=0x2
    ; TSS descriptor (16 bytes) will be filled at runtime
gdt_tss_low:  dq 0
gdt_tss_high: dq 0
gdt64_end:

gdt64_desc:
    dw gdt64_end - gdt64 - 1
    dq gdt64

; 64-bit TSS structure (size 104 bytes)
align 16
tss64:
    dd 0                          ; reserved0 (4 bytes)
    dq kernel_stack_top           ; rsp0
    dq 0                          ; rsp1
    dq 0                          ; rsp2
    dq 0                          ; reserved1
    dq ist1_stack_top             ; ist1
    dq 0                          ; ist2
    dq 0                          ; ist3
    dq 0                          ; ist4
    dq 0                          ; ist5
    dq 0                          ; ist6
    dq 0                          ; ist7
    dq 0                          ; reserved2
    dw 0                          ; reserved3
    dw 0                          ; iopb offset (0 = no IO bitmap)

; IST1 stack (8KB)
align 16
ist1_stack:
    times 8192 db 0
GLOBAL ist1_stack
GLOBAL ist1_stack_top
ist1_stack_top:

; Kernel RSP0 stack (16KB)
align 16
kernel_stack:
    times 16384 db 0
GLOBAL kernel_stack
GLOBAL kernel_stack_top
kernel_stack_top:

EXTERN gdt_load

setup_gdt_tss:
    push rbp
    mov rbp, rsp

    ; Fill TSS descriptor with base and limit
    ; TSS limit = size - 1 = 104 - 1 = 103 (0x67)
    mov rax, tss64
    mov rdx, rax
    mov rcx, 0x0000000000000067       ; limit low (0x0067)
    ; low 16 bits: limit, next 24 bits: base[0..23]
    ; For simplicity build pieces:
    ; gdt_tss_low layout:
    ; bits 0..15: limit
    ; bits 16..39: base[0..23]
    ; bits 40..47: type=0x9 (AVL TSS64), P=1 -> 10001001b = 0x89
    ; bits 48..51: limit[16..19]
    ; bits 52..55: flags (must be 0),
    ; bits 56..63: base[24..31]

    ; Compose low 8 bytes
    mov r8, rax                    ; base
    mov r9, rcx                    ; limit
    xor r10, r10
    ; limit low 16
    mov r10w, r9w                  ; bits 0..15
    ; base 0..23 -> bits 16..39
    mov r11, r8
    and r11, 0xFFFFFF
    shl r11, 16
    or r10, r11
    ; type(0x9) + P(1) -> 0x89 at bits 40..47
    mov r12, 0x89
    shl r12, 40
    or r10, r12
    ; limit high (bits 16..19) are zero for 0x67 -> already zero
    ; base[24..31] -> bits 56..63
    mov r11, r8
    shr r11, 24
    and r11, 0xFF
    shl r11, 56
    or r10, r11
    mov [gdt_tss_low], r10

    ; High 8 bytes of descriptor = base[32..63]
    mov r11, rax
    shr r11, 32
    mov [gdt_tss_high], r11


    ; Load GDT using existing helper (reloads CS and data segs)
    lea rdi, [rel gdt64_desc]
    call gdt_load


    ; Load TR with TSS selector (0x18)
    mov ax, 0x18
    ltr ax


    pop rbp
    ret

; ============================================
; Setup minimal IDT with default handlers
; ============================================
setup_idt:
    push rbp
    mov rbp, rsp
    
    ; IDT will be at 0x90000
    mov rdi, 0x90000
    
    ; Setup all 256 IDT entries with default handler
    xor rcx, rcx
    mov rax, exception_handler  ; Address of default handler
    ; Use the current 64-bit code segment for IDT gates
    mov ax, cs
    movzx r8d, ax               ; r8d = selector
    
.setup_idt_loop:
    ; Create IDT entry for exception
    ; Format: offset_low(2) | selector(2) | ist(1) | flags(1) | offset_mid(2) | offset_high(4) | reserved(4)
    
    ; offset_low = rax & 0xFFFF
    mov edx, eax
    and edx, 0xFFFF
    mov [rdi], dx
    
    ; selector = current CS
    mov word [rdi + 2], r8w
    
    ; ist = 0 (or 1 for #DF), flags = 0x8E (present, ring 0, interrupt gate)
    mov byte [rdi + 4], 0
    cmp rcx, 8                  ; vector 8 = #DF
    jne .no_ist
    mov byte [rdi + 4], 1       ; use IST1 for double fault
.no_ist:
    mov byte [rdi + 5], 0x8E
    
    ; offset_mid = (rax >> 16) & 0xFFFF
    mov rdx, rax
    shr rdx, 16
    and edx, 0xFFFF
    mov [rdi + 6], dx
    
    ; offset_high = (rax >> 32) & 0xFFFFFFFF
    mov rdx, rax
    shr rdx, 32
    mov [rdi + 8], edx
    
    ; reserved = 0
    mov dword [rdi + 12], 0
    
    ; Move to next IDT entry (16 bytes each)
    add rdi, 16
    inc rcx
    cmp rcx, 256
    jl .setup_idt_loop
    
    ; Load IDT
    mov rax, 0x90000  ; IDT base
    mov rcx, (256 * 16 - 1)  ; IDT limit (size - 1)
    
    ; Build IDT descriptor on stack
    sub rsp, 10
    mov [rsp], cx     ; Limit (2 bytes)
    mov [rsp + 2], rax  ; Base (8 bytes)
    
    lidt [rsp]
    add rsp, 10
    
    ; IDT loaded

    pop rbp
    ret

; ============================================
; Default exception handler
; ============================================
exception_handler:
    ; Output exception marker to serial
    mov dx, 0x3F8
    mov al, 'E'
    out dx, al
    mov al, 'X'
    out dx, al
    mov al, 'C'
    out dx, al
    mov al, 13
    out dx, al
    mov al, 10
    out dx, al
    
    ; Halt forever
    jmp .exc_hang

.exc_hang:
    hlt
    jmp .exc_hang

; Mark stack as non-executable
SECTION .note.GNU-stack noalloc noexec nowrite progbits

SECTION .rodata
kernel_start_msg: db "[KERNEL] START", 13, 10, 0