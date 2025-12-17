BITS 16
ORG 0x7C00

start:
    ; Setup segments
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, 0x7C00

    ; Print loading message
    mov si, msg_loading
    call print_string

    ; Load kernel from disk (sectors 2+)
    mov ah, 0x02           ; BIOS read sectors
    mov al, 32             ; Read 32 sectors (16KB kernel)
    mov ch, 0              ; Cylinder 0
    mov cl, 2              ; Start from sector 2
    mov dh, 0              ; Head 0
    mov bx, 0x1000         ; Load to 0x1000 (temp location)
    mov es, bx
    xor bx, bx
    int 0x13
    jc disk_error

    ; Enable A20 line
    call enable_a20

    ; Query and set VESA graphics mode
    call setup_vesa_mode

    ; Load GDT
    lgdt [gdt_descriptor]

    ; Enter protected mode
    mov eax, cr0
    or eax, 1
    mov cr0, eax

    ; Far jump to 32-bit code
    jmp CODE_SEG:protected_mode_start

enable_a20:
    in al, 0x92
    or al, 2
    out 0x92, al
    ret

setup_vesa_mode:
    ; Get VESA VBE info
    mov ax, 0x4F00
    mov di, vbe_info_block
    int 0x10
    cmp ax, 0x004F
    jne .no_vesa
    
    ; Try to set mode 0x118 (1024x768x32)
    ; or 0x115 (800x600x32)
    mov ax, 0x4F02
    mov bx, 0x4118         ; Mode 0x118 with LFB bit (0x4000)
    int 0x10
    cmp ax, 0x004F
    je .mode_set
    
    ; Try 800x600x32 as fallback
    mov ax, 0x4F02
    mov bx, 0x4115         ; Mode 0x115 with LFB bit
    int 0x10
    cmp ax, 0x004F
    je .mode_set
    
    ; Try 640x480x32 as fallback
    mov ax, 0x4F02
    mov bx, 0x4112         ; Mode 0x112 with LFB bit
    int 0x10
    
.mode_set:
    ; Get mode info for the set mode
    mov ax, 0x4F01
    mov cx, 0x0118         ; Query mode 0x118
    mov di, vbe_mode_info
    int 0x10
    ret
    
.no_vesa:
    ; Fall back to text mode if VESA not available
    ret

print_string:
    lodsb
    or al, al
    jz .done
    mov ah, 0x0E
    mov bh, 0
    mov bl, 0x07
    int 0x10
    jmp print_string
.done:
    ret

disk_error:
    mov si, msg_disk_error
    call print_string
    jmp hang

hang:
    hlt
    jmp hang

msg_loading:     db "Loading 64-bit kernel...", 13, 10, 0
msg_disk_error:  db "Disk error!", 13, 10, 0

; ========== 32-bit Protected Mode ==========
BITS 32
protected_mode_start:
    ; Setup segments
    mov ax, DATA_SEG
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax
    mov esp, 0x90000

    ; Setup paging for long mode
    call setup_page_tables

    ; Copy kernel from 0x10000 to 0x100000 (1MB)
    mov esi, 0x10000
    mov edi, 0x100000
    mov ecx, 0x4000        ; Copy 16KB
    rep movsb

    ; Enable PAE
    mov eax, cr4
    or eax, 0x20           ; CR4.PAE = bit 5
    mov cr4, eax

    ; Load PML4 address
    mov eax, 0x70000
    mov cr3, eax

    ; Enable long mode (set EFER.LME)
    mov ecx, 0xC0000080    ; EFER MSR
    rdmsr
    or eax, 0x100          ; LME bit
    wrmsr

    ; Enable paging (CR0.PG)
    mov eax, cr0
    or eax, 0x80000000
    mov cr0, eax

    ; Jump to 64-bit code
    jmp CODE64_SEG:long_mode_start

setup_page_tables:
    ; Clear page table area at 0x70000
    mov edi, 0x70000
    mov ecx, 0x5000 / 4    ; Clear 20KB (5 tables)
    xor eax, eax
    rep stosd

    ; Setup PML4 (at 0x70000)
    mov dword [0x70000], 0x71003  ; Point to PDPT, present+write

    ; Setup PDPT (at 0x71000)
    mov dword [0x71000], 0x72003  ; Point to PD, present+write

    ; Setup PD (at 0x72000) - identity map first 2MB
    mov dword [0x72000], 0x73003  ; Point to PT, present+write

    ; Setup PT (at 0x73000) - map 512 pages (2MB)
    mov edi, 0x73000
    mov eax, 0x003         ; Present + Write
    mov ecx, 512
.map_pt:
    stosd
    add eax, 0x1000
    loop .map_pt

    ret

; ========== 64-bit Long Mode ==========
BITS 64
long_mode_start:
    ; Setup segment registers
    mov ax, DATA64_SEG
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax

    ; Jump to kernel
    jmp 0x100000

; ========== GDT ==========
align 8
gdt_start:
    ; Null descriptor
    dq 0

gdt_code_32:
    dw 0xFFFF              ; Limit low
    dw 0                   ; Base low
    db 0                   ; Base mid
    db 0x9A                ; Access (present, ring 0, code, executable, readable)
    db 0xCF                ; Flags + Limit high
    db 0                   ; Base high

gdt_data_32:
    dw 0xFFFF
    dw 0
    db 0
    db 0x92                ; Access (present, ring 0, data, writable)
    db 0xCF
    db 0

gdt_code_64:
    dw 0xFFFF
    dw 0
    db 0
    db 0x9A
    db 0xAF                ; Flags: L=1 (64-bit), D=0
    db 0

gdt_data_64:
    dw 0xFFFF
    dw 0
    db 0
    db 0x92
    db 0xAF
    db 0

gdt_end:

gdt_descriptor:
    dw gdt_end - gdt_start - 1
    dd gdt_start

CODE_SEG    equ gdt_code_32 - gdt_start
DATA_SEG    equ gdt_data_32 - gdt_start
CODE64_SEG  equ gdt_code_64 - gdt_start
DATA64_SEG  equ gdt_data_64 - gdt_start

; VESA VBE structures
align 16
vbe_info_block:
    times 512 db 0

align 16
vbe_mode_info:
    times 256 db 0

times 510-($-$$) db 0
dw 0xAA55