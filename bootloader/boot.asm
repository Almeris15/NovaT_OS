BITS 16
ORG 0x7C00

start:
    ; Setup segments
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, 0x7C00
    cld                    ; Ensure forward string ops
    
    ; Save boot drive number (BIOS passes it in DL)
    mov [boot_drive], dl

    ; Load stage2 bootloader from sector 2 (1 sector = 512 bytes)
    mov ah, 0x02           ; BIOS read sectors
    mov al, 8              ; Read 8 sectors for stage2 (4KB should be enough)
    mov ch, 0              ; Cylinder 0
    mov cl, 2              ; Start from sector 2
    mov dh, 0              ; Head 0
    mov dl, [boot_drive]   ; Use saved boot drive
    mov bx, 0x7E00         ; Load stage2 right after MBR
    int 0x13
    jc disk_error

    ; Jump to stage2 (pass boot drive in DL)
    mov dl, [boot_drive]
    jmp 0x0000:0x7E00


enable_a20:
    in al, 0x92
    or al, 2
    out 0x92, al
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

msg_loading:         db "Loading...", 13, 10, 0
msg_stage2_loaded:   db "S2 OK", 13, 10, 0
msg_disk_error:      db "Disk error!", 13, 10, 0
boot_drive:          db 0

; Pad to 510 bytes and add boot signature
times 510-($-$$) db 0
dw 0xAA55

; ========== STAGE 2 BOOTLOADER ==========
; This starts at sector 2, loaded to 0x7E00
stage2_start:
    ; Save boot drive number passed from stage1 in DL
    mov [stage2_boot_drive], dl
    
    ; Reset segments for stage2 (flat real mode)
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, 0x7C00
    cld                    ; Ensure forward string ops for stage2
    
    ; Initialize serial port (COM1) for debugging
    mov dx, 0x3F8 + 1    ; COM1 + 1 (IER)
    xor al, al
    out dx, al           ; Disable interrupts
    mov dx, 0x3F8 + 3    ; COM1 + 3 (LCR)
    mov al, 0x80
    out dx, al           ; Enable DLAB
    mov dx, 0x3F8        ; COM1 (DLL)
    mov al, 0x03
    out dx, al           ; Divisor low byte (38400 baud)
    mov dx, 0x3F8 + 1    ; COM1 + 1 (DLH)
    xor al, al
    out dx, al           ; Divisor high byte
    mov dx, 0x3F8 + 3    ; COM1 + 3 (LCR)
    mov al, 0x03
    out dx, al           ; 8 bits, no parity, 1 stop bit
    
    ; Enable A20 line
    call stage2_enable_a20
    
    ; Reset segments before disk operations
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    
    ; Announce kernel load
    mov si, msg_loading_kernel
    call stage2_print
    push cx
    mov si, msg_loading_kernel
    call serial_write
    pop cx

    ; Read kernel from disk into 0x20000 using LBA, 1 sector per call
    ; Initialize DAP
    mov byte [disk_packet], 0x10      ; packet size
    mov byte [disk_packet + 1], 0
    mov word [disk_packet + 4], 0x0000 ; offset
    mov word [disk_packet + 6], 0x2000 ; segment
    mov dword [disk_packet + 8], 10    ; starting LBA low
    mov dword [disk_packet + 12], 0    ; starting LBA high

    mov cx, 198                        ; sectors to load (~ kernel size)
.lba_read_loop:
    cmp cx, 0
    je .read_ok
    mov word [disk_packet + 2], 1      ; one sector per call
    mov ah, 0x42
    xor al, al
    mov dl, [stage2_boot_drive]
    mov si, disk_packet
    push cx                ; preserve loop counter (BIOS may clobber)
    int 0x13
    pop cx
    jc .read_fail
    ; advance dest by 512
    add word [disk_packet + 4], 512
    jnc .no_wrap2
    add word [disk_packet + 6], 0x1000
.no_wrap2:
    ; advance LBA by 1
    mov eax, 1
    add dword [disk_packet + 8], eax
    adc dword [disk_packet + 12], 0
    dec cx
    jmp .lba_read_loop

.read_fail:
    mov si, msg_disk_failed
    call stage2_print
    push cx
    mov si, msg_disk_failed
    call serial_write
    pop cx
    jmp stage2_hang

.read_ok:
    mov si, msg_disk_success
    call stage2_print
    push cx
    mov si, msg_disk_success
    call serial_write
    pop cx

    ; Report kernel loaded (on disk read completion)
    mov si, msg_kernel_loaded
    call stage2_print
    push cx
    mov si, msg_kernel_loaded
    call serial_write
    pop cx

.kernel_verify_ok:
    ; Keep flat segments
    xor ax, ax
    mov ds, ax
    mov es, ax

    ; Ensure we're in text mode
    mov ax, 0x0003
    int 0x10

    ; Load GDT and enter protected mode
    cli                    ; Disable interrupts

    ; Set GDT descriptor limit and base explicitly
    mov word [gdt_descriptor], (gdt_end - gdt_start - 1)
    mov dword [gdt_descriptor + 2], (0x7E00 + (gdt_start - stage2_start))
    lgdt [gdt_descriptor]

    ; Report GDT loaded
    mov si, msg_gdt_loaded
    call stage2_print
    push cx
    mov si, msg_gdt_loaded
    call serial_write
    pop cx

    ; Enter protected mode
    mov eax, cr0
    or eax, 1
    mov cr0, eax

    ; Far jump via pointer with absolute 32-bit offset
    mov dword [pm_jump_target], (0x7E00 + (protected_mode_start - stage2_start))
    mov word  [pm_jump_target + 4], CODE_SEG
    jmp dword far [pm_jump_target]


stage2_print:
    lodsb
    or al, al
    jz .done
    mov ah, 0x0E
    mov bh, 0
    mov bl, 0x07
    int 0x10
    jmp short stage2_print
.done:
    ret

; Real-mode direct serial putc on COM1 (0x3F8)
rm_serial_char:
    push ax
    push dx
.rm_wait:
    mov dx, 0x3FD
    in al, dx
    test al, 0x20
    jz .rm_wait
    pop dx                 ; restore original DX
    pop ax                 ; restore AL = char
    mov dx, 0x3F8
    out dx, al
    ret

stage2_enable_a20:
    in al, 0x92
    or al, 2
    out 0x92, al
    ret

serial_write:
    push ax
    push dx
    push si
.loop:
    lodsb
    or al, al
    jz .done
    mov ah, 0x01         ; BIOS serial transmit
    mov dx, 0            ; COM1
    int 0x14
    jmp short .loop
.done:
    pop si
    pop dx
    pop ax
    ret

print_serial_char:
    push ax
    push dx
    mov ah, 0x01
    mov dx, 0
    int 0x14
    pop dx
    pop ax
    ret

print_hex_nibble:
    push ax
    cmp al, 10
    jl .digit
    add al, 'A' - 10
    jmp .print
.digit:
    add al, '0'
.print:
    call print_serial_char
    pop ax
    ret

stage2_disk_error:
    mov si, msg_stage2_disk_error
    call stage2_print
    jmp stage2_hang

stage2_hang:
    hlt
    jmp stage2_hang

stage2_boot_drive:     db 0
msg_serial_start:      db "[BOOT] Stage2 starting", 13, 10, 0
msg_serial_2:          db "[BOOT] After VGA print", 13, 10, 0
msg_serial_a20:        db "[BOOT] Before A20", 13, 10, 0
msg_serial_a20_done:   db "[BOOT] A20 enabled", 13, 10, 0
msg_serial_load:       db "[BOOT] Loading kernel", 13, 10, 0
msg_serial_read:       db "[BOOT] About to read disk", 13, 10, 0
msg_serial_before_int: db "[BOOT] Calling int 0x13", 13, 10, 0
msg_lba_available:     db "[BOOT] LBA extensions available", 13, 10, 0
msg_no_lba:            db "[BOOT] LBA not available, using CHS", 13, 10, 0
msg_serial_after_int:  db "[BOOT] Returned from int 0x13", 13, 10, 0
msg_serial_read_ok:    db "[BOOT] Disk read SUCCESS", 13, 10, 0
msg_serial_disk_fail:  db "[BOOT] Disk read FAILED", 13, 10, 0
msg_serial_kernel_loaded: db "[BOOT] Kernel loaded", 13, 10, 0
msg_serial_text_mode:  db "[BOOT] Setting text mode", 13, 10, 0
msg_serial_text_done:  db "[BOOT] Text mode set", 13, 10, 0
msg_serial_pmode:      db "[BOOT] Entering protected mode", 13, 10, 0
msg_serial_load_gdt:   db "[BOOT] Loading GDT", 13, 10, 0
msg_serial_gdt_loaded: db "[BOOT] GDT loaded", 13, 10, 0
msg_serial_pm_entered: db "[BOOT] Protected mode enabled", 13, 10, 0
pm_serial_msg:         db "[BOOT] PM start", 13, 10, 0
pm_after_vga_msg:      db "[BOOT] PM VGA M", 13, 10, 0
boot_jump_msg:         db "[BOOT] Jumping to kernel", 13, 10, 0
kchk_msg:              db "[BOOT] KCHK:", 32, 0
boot_exc_msg:          db "[BOOT] EXC: page fault", 13, 10, 0
msg_stage2:            db "2", 0
msg_a20:               db "A", 0
msg_a20_done:          db "a", 0
msg_loading_kernel:    db "loading Kernel", 13, 10, 0
msg_before_read:       db "r", 0
msg_lba_fail:          db "l", 0
msg_read_ok:           db "R", 0
msg_disk_x:            db "X", 0
msg_kernel_loaded:     db "Kernel loaded", 13, 10, 0
msg_pmode:             db "P", 0
msg_disk_failed:       db "disk read FAILED", 13, 10, 0
msg_disk_success:      db "disk read SUCCESS", 13, 10, 0
msg_gdt_loaded:        db "GDT loaded", 13, 10, 0
msg_stage2_disk_error: db "ERR", 13, 10, 0

; Disk address packet for LBA read
align 4
disk_packet:
    db 0x10                ; Packet size (16 bytes)
    db 0                   ; Reserved (0)
    dw 198                 ; Number of sectors to read (198 * 512 = ~99 KiB)
    dw 0x0000              ; Offset (0x0000)
    dw 0x2000              ; Segment (0x2000, so 0x2000:0x0000 = 0x20000)
    dq 10                  ; Starting LBA sector (sector 10)

setup_vesa_mode:
    ; Simple VESA setup - try basic mode or skip
    ; Set text mode first to ensure we have a working display
    mov ax, 0x0003
    int 0x10
    
    ; Try to set a simple VESA mode (optional)
    mov ax, 0x4F02
    mov bx, 0x4112         ; Mode 0x112 (640x480x32) with LFB bit
    int 0x10
    ; Don't check result - if it fails, we'll use text mode
    ret


; ========== 32-bit Protected Mode ==========
BITS 32
protected_mode_start:
    cld
    ; Immediately set up data segments to avoid #GP on memory ops
    mov ax, DATA_SEG
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax

    ; Set up a temporary stack
    mov esp, 0x90000

    ; Re-init serial in protected mode for logging
    mov dx, 0x3F8 + 1
    xor al, al
    out dx, al
    mov dx, 0x3F8 + 3
    mov al, 0x80
    out dx, al
    mov dx, 0x3F8
    mov al, 0x03
    out dx, al
    mov dx, 0x3F8 + 1
    xor al, al
    out dx, al
    mov dx, 0x3F8 + 3
    mov al, 0x03
    out dx, al

    ; Setup paging for long mode
    call setup_page_tables

    ; Copy kernel from 0x20000 to 0x100000
    mov esi, 0x20000
    mov edi, 0x100000
    mov ecx, (198 * 512)
    rep movsb

    ; Enable PAE (Physical Address Extension) for long mode
    mov eax, cr4
    or eax, 0x20           ; CR4.PAE = bit 5
    mov cr4, eax

    ; Write '6' to show PAE enabled
    mov byte [0xB8008], '6'
    mov byte [0xB8009], 0x0F

    ; Load PML4 address
    mov eax, 0x70000
    mov cr3, eax

    ; Enable long mode (set EFER.LME)
    mov ecx, 0xC0000080    ; EFER MSR
    rdmsr
    or eax, 0x100          ; LME bit
    wrmsr

    ; Write '7' to show long mode enabled
    mov byte [0xB800A], '7'
    mov byte [0xB800B], 0x0F

    ; Enable paging (CR0.PG)
    mov eax, cr0
    or eax, 0x80000000
    mov cr0, eax

    ; Write '8' before jumping to 64-bit
    mov byte [0xB800C], '8'
    mov byte [0xB800D], 0x0F

    ; Far jump to 64-bit code segment
    jmp CODE64_SEG:long_mode_start

setup_page_tables:
    ; Clear page table area at 0x70000
    mov edi, 0x70000
    mov ecx, 0x6000 / 4    ; Clear 24KB (6 tables: PML4, PDPT, 2 PDs, 2 PTs)
    xor eax, eax
    rep stosd

    ; Setup PML4 (at 0x70000)
    mov dword [0x70000], 0x71003  ; Point to PDPT, present+write
    mov dword [0x70004], 0         ; High dword
    ; Mirror lower-half PML4 entry into upper half (PML4[511]) so the
    ; kernel high-half virtual range maps the same physical memory. This
    ; allows the kernel to access physical addresses via KERNEL_BASE + paddr.
    mov dword [0x70000 + 256*8], 0x71003
    mov dword [0x70000 + 256*8 + 4], 0

    ; Setup PDPT (at 0x71000)
    mov dword [0x71000], 0x72003  ; Point to first PD, present+write
    mov dword [0x71004], 0         ; High dword
    ; Setup first PD (at 0x72000) - map low physical memory using 2MB pages
    ; Map enough entries to cover early physical memory (map first 16MB)
    mov edi, 0x72000
    mov ebx, 0x0          ; starting physical base
    mov ecx, 8            ; 8 entries * 2MB = 16MB
.map_pd_2mb:
    mov eax, ebx
    or eax, 0x83          ; Present + Write + PS (page-size = 2MB)
    mov dword [edi], eax
    mov dword [edi + 4], 0
    add ebx, 0x200000
    add edi, 8
    loop .map_pd_2mb

    ret

; Helper functions for protected mode
pm_serial_puts:
    ; Print inline null-terminated string after call
    pop esi                ; Get return address (points to string)
.loop:
    lodsb
    test al, al
    jz .done
    push esi
    mov bl, al
.wait:
    mov dx, 0x3FD
    in al, dx
    test al, 0x20
    jz .wait
    mov dx, 0x3F8
    mov al, bl
    out dx, al
    pop esi
    jmp .loop
.done:
    jmp esi                ; Jump past the string (esi points after null)

pm_serial_char:
    push dx
.wait:
    mov dx, 0x3FD
    in al, dx
    test al, 0x20
    jz .wait
    mov dx, 0x3F8
    out dx, al
    pop dx
    ret

pm_hex_nibble:
    and al, 0x0F
    cmp al, 9
    jbe .digit
    add al, 87             ; 'a' - 10
    jmp .out
.digit:
    add al, 48             ; '0'
.out:
    call pm_serial_char
    ret

; ========== 64-bit Long Mode ==========
BITS 64
long_mode_start:
    ; Jump to kernel (absolute) in 64-bit mode
    mov rax, 0x100000
    jmp rax

; 64-bit page fault handler
exc_pf_handler:
    mov rax, 0xB8000
    mov byte [rax + 40], 'E'
    mov byte [rax + 41], 0x4F
    mov esi, boot_exc_msg
.pf_loop:
    lodsb
    test al, al
    jz .pf_done
.pf_wait:
    mov dx, 0x3FD
    in al, dx
    test al, 0x20
    jz .pf_wait
    mov dx, 0x3F8
    out dx, al
    jmp .pf_loop
.pf_done:
    hlt
    jmp .pf_done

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

; Far jump pointers (m16:32)
pm_jump_target:
    dd 0
    dw 0
lm_jump_target:
    dd 0
    dw 0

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

; 32-bit IDT structures
align 8
idt32:
    times 256 db 0
align 8
idt32_desc:
    dw 0
    dd 0

; 64-bit IDT structures
align 16
idt64:
    times 256 dq 0, 0
idt64_end:
align 16
idt64_desc:
    dw 0
    dq 0

; Embed kernel image (built at compile time)
align 16
kernel_image:
    incbin "build/kernel.bin"
kernel_image_end:
