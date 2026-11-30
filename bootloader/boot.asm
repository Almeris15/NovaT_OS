BITS 16
ORG 0x7C00

BOOT_PARAMS_ADDR equ 0x4F00
BOOT_PARAMS_MAGIC equ 0x41564F4E
BOOT_PARAMS_VERSION equ 3
BOOT_PARAMS_SIZE equ 152
E820_MAP_ADDR equ 0x5000
E820_ENTRY_SIZE equ 24
E820_MAX_ENTRIES equ 64

; VBE scratch buffers live between the E820 map and the boot sector/stage2.
VBE_INFO_ADDR equ 0x6000
VBE_MODE_ADDR equ 0x6200
VBE_LINEAR_MODE equ 0x4000

; Some VBE BIOSes clobber segment registers; restore the flat real-mode view
; while preserving AX (which carries the VBE status word).
%macro VBE_RESET_SEGS 0
    push ax
    xor ax, ax
    mov ds, ax
    mov es, ax
    pop ax
%endmacro

; Boot-test injection marker lives in the boot sector padding so the test
; harness can patch a case id into a copy of the image.
BOOT_TEST_MAGIC equ 0x54534554
BOOT_TEST_MARKER equ 0x7DF0
BOOT_TEST_CASE equ 0x7DF4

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
    mov si, msg_disk_error
    call serial_print
    jmp hang

hang:
    hlt
    jmp hang

serial_print:
    lodsb
    test al, al
    jz .done
    mov dx, 0x3F8
    out dx, al
    jmp serial_print
.done:
    ret

msg_loading:         db "Loading...", 13, 10, 0
msg_stage2_loaded:   db "S2 OK", 13, 10, 0
msg_disk_error:      db "Disk error!", 13, 10, 0
boot_drive:          db 0

; Injection marker: the harness rewrites bytes at file offset 0x1F4.
times 0x1F0-($-$$) db 0
boot_test_marker_data: dd BOOT_TEST_MAGIC
boot_test_case_data:   db 0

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
    
    call collect_e820
    jc stage2_e820_error
    call apply_boot_test_injection
    call validate_e820
    jc stage2_e820_error
    call validate_kernel_memory
    jc stage2_memory_error
    call validate_disk_capacity
    jc stage2_disk_capacity_error

    ; Select a linear framebuffer mode when VBE is available. Failure leaves
    ; the v3 framebuffer record zeroed and the kernel keeps the text console.
    call vbe_configure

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

    mov ecx, [kernel_sectors]          ; sectors to load
.lba_read_loop:
    cmp ecx, 0
    je .read_ok
    mov word [disk_packet + 2], 1      ; one sector per call
    mov ah, 0x42
    xor al, al
    mov dl, [stage2_boot_drive]
    mov si, disk_packet
    push ecx               ; preserve loop counter (BIOS may clobber)
    int 0x13
    pop ecx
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
    dec ecx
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
    mov ax, 0x2000
    mov es, ax
    cmp dword [es:0], 0x41564F4E
    jne .kernel_invalid
    cmp dword [es:4], 1
    jne .kernel_invalid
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
    jmp .kernel_verified

.kernel_invalid:
    mov si, msg_kernel_signature_error
    call stage2_print
    mov si, msg_kernel_signature_error
    call serial_write
    jmp stage2_hang

.kernel_verified:
    ; Keep flat segments
    xor ax, ax
    mov ds, ax
    mov es, ax

    ; Enter protected mode
    cli                    ; Disable interrupts

    ; Report GDT loaded. This must happen before lgdt: the VBE teletype path
    ; runs BIOS code that leaves its own GDT in GDTR, which would make the
    ; protected-mode far jump fault on selector 8.
    mov si, msg_gdt_loaded
    call stage2_print
    push cx
    mov si, msg_gdt_loaded
    call serial_write
    pop cx

    ; Set GDT descriptor limit and base explicitly
    mov word [gdt_descriptor], (gdt_end - gdt_start - 1)
    mov dword [gdt_descriptor + 2], (0x7E00 + (gdt_start - stage2_start))
    lgdt [gdt_descriptor]

    ; Far jump via pointer with absolute 32-bit offset. Prepare the pointer
    ; while still in real mode so the jump is the first protected-mode action.
    mov dword [pm_jump_target], (0x7E00 + (protected_mode_start - stage2_start))
    mov word  [pm_jump_target + 4], CODE_SEG

    mov eax, cr0
    or eax, 1
    mov cr0, eax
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
    mov si, msg_stage2_disk_error
    call serial_write
    jmp stage2_hang

stage2_e820_error:
    mov si, msg_e820_error
    call stage2_print
    mov si, msg_e820_error
    call serial_write
    jmp stage2_hang

stage2_memory_error:
    mov si, msg_memory_error
    call stage2_print
    mov si, msg_memory_error
    call serial_write
    jmp stage2_hang

stage2_disk_capacity_error:
    mov si, msg_disk_capacity_error
    call stage2_print
    mov si, msg_disk_capacity_error
    call serial_write
    jmp stage2_hang

; Optional fault injection driven by the test harness. The case id is patched
; into the boot-sector padding before boot; production images carry zero.
apply_boot_test_injection:
    cmp dword [BOOT_TEST_MARKER], BOOT_TEST_MAGIC
    jne .done
    mov al, [BOOT_TEST_CASE]
    test al, al
    jz .done
    cmp al, 1
    je .malformed_e820
    cmp al, 2
    je .no_usable_memory
    cmp al, 3
    je .oversized_kernel
    cmp al, 4
    je .reserved_overlap
    mov si, msg_injection_unknown
    call stage2_print
    mov si, msg_injection_unknown
    call serial_write
    jmp stage2_hang
.malformed_e820:
    ; Zero the first entry length so map validation rejects it.
    mov dword [E820_MAP_ADDR + 8], 0
    mov dword [E820_MAP_ADDR + 12], 0
    ret
.no_usable_memory:
    ; Turn every reported region into reserved memory.
    mov si, E820_MAP_ADDR
    mov cx, [BOOT_PARAMS_ADDR + 16]
.loop_no_usable:
    mov dword [si + 16], 2
    add si, E820_ENTRY_SIZE
    loop .loop_no_usable
    ret
.oversized_kernel:
    ; Claim a kernel image far larger than the disk can hold.
    mov dword [kernel_sectors], 0x00FFFFFF
    ret
.reserved_overlap:
    ; Append a reserved region that overlaps the kernel staging range.
    movzx eax, word [BOOT_PARAMS_ADDR + 16]
    cmp eax, E820_MAX_ENTRIES
    jae .done
    imul eax, eax, E820_ENTRY_SIZE
    add eax, E820_MAP_ADDR
    mov edi, eax
    mov dword [edi], 0x00100000
    mov dword [edi + 4], 0
    mov dword [edi + 8], 0x00200000
    mov dword [edi + 12], 0
    mov dword [edi + 16], 2
    mov dword [edi + 20], 1
    inc dword [BOOT_PARAMS_ADDR + 16]
    ret
.done:
    ret

; Reject malformed E820 entries before any of them are trusted.
validate_e820:
    mov si, E820_MAP_ADDR
    mov cx, [BOOT_PARAMS_ADDR + 16]
    test cx, cx
    jz .failed
.check:
    cmp dword [si + 16], 0
    je .failed
    cmp dword [si + 20], 1
    jne .next
    mov eax, [si + 8]
    mov edx, [si + 12]
    test eax, eax
    jnz .length_ok
    test edx, edx
    jz .failed
.length_ok:
    mov eax, [si]
    mov edx, [si + 4]
    add eax, [si + 8]
    adc edx, [si + 12]
    jc .failed
.next:
    add si, E820_ENTRY_SIZE
    loop .check
    clc
    ret
.failed:
    stc
    ret

collect_e820:
    mov dword [BOOT_PARAMS_ADDR], BOOT_PARAMS_MAGIC
    mov word [BOOT_PARAMS_ADDR + 4], BOOT_PARAMS_VERSION
    mov word [BOOT_PARAMS_ADDR + 6], BOOT_PARAMS_SIZE
    mov dword [BOOT_PARAMS_ADDR + 8], E820_MAP_ADDR
    mov dword [BOOT_PARAMS_ADDR + 12], 0
    mov dword [BOOT_PARAMS_ADDR + 16], 0
    mov dword [BOOT_PARAMS_ADDR + 20], E820_ENTRY_SIZE
    mov dword [BOOT_PARAMS_ADDR + 24], 0x00100000
    mov dword [BOOT_PARAMS_ADDR + 28], 0
    mov dword [BOOT_PARAMS_ADDR + 32], KERNEL_BYTES
    mov dword [BOOT_PARAMS_ADDR + 36], 0
    mov dword [BOOT_PARAMS_ADDR + 40], KERNEL_SECTORS
    movzx eax, byte [stage2_boot_drive]
    mov dword [BOOT_PARAMS_ADDR + 44], eax
    mov dword [BOOT_PARAMS_ADDR + 48], KERNEL_MEMORY_END
    mov dword [BOOT_PARAMS_ADDR + 52], 0
    mov dword [BOOT_PARAMS_ADDR + 56], KERNEL_ENTRY
    mov dword [BOOT_PARAMS_ADDR + 60], 0
    mov dword [BOOT_PARAMS_ADDR + 64], 0
    mov dword [BOOT_PARAMS_ADDR + 68], 0

    ; Version-3 extension: no framebuffer, no signature record, and no TCG2
    ; event log on the legacy BIOS path yet. The UEFI loader fills the
    ; framebuffer record from GOP.
    cld
    mov di, BOOT_PARAMS_ADDR + 72
    mov cx, BOOT_PARAMS_SIZE - 72
    xor al, al
    rep stosb

    mov di, E820_MAP_ADDR
    xor ebx, ebx
.next_entry:
    cmp dword [BOOT_PARAMS_ADDR + 16], E820_MAX_ENTRIES
    jae .failed
    mov dword [es:di + 20], 1
    push ds
    push es
    push di
    xor ax, ax
    mov es, ax
    mov eax, 0xE820
    mov edx, 0x534D4150
    mov ecx, E820_ENTRY_SIZE
    int 0x15
    pop di
    pop es
    pop ds
    jc .failed
    cmp eax, 0x534D4150
    jne .failed
    cmp cx, 20
    jb .failed
    inc dword [BOOT_PARAMS_ADDR + 16]
    add di, E820_ENTRY_SIZE
    test ebx, ebx
    jnz .next_entry
    cmp dword [BOOT_PARAMS_ADDR + 16], 0
    je .failed
    clc
    ret
.failed:
    stc
    ret

validate_kernel_memory:
    mov si, E820_MAP_ADDR
    mov cx, [BOOT_PARAMS_ADDR + 16]
.check_entry:
    cmp dword [si + 16], 1
    jne .next
    test dword [si + 20], 1
    jz .next
    cmp dword [si + 4], 0
    jne .next
    mov eax, [si]
    cmp eax, 0x00100000
    ja .next
    mov eax, [si + 8]
    mov edx, [si + 12]
    add eax, [si]
    adc edx, [si + 4]
    jc .next
    test edx, edx
    jnz .found
    cmp eax, KERNEL_MEMORY_END
    jae .found
.next:
    add si, E820_ENTRY_SIZE
    loop .check_entry
    stc
    ret
.found:
    clc
    ret

validate_disk_capacity:
    mov word [edd_parameters], 0x1E
    mov si, edd_parameters
    mov dl, [stage2_boot_drive]
    mov ah, 0x48
    int 0x13
    jc .failed
    cmp word [edd_parameters + 24], 512
    jne .failed
    mov eax, [edd_parameters + 16]
    mov edx, [edd_parameters + 20]
    test edx, edx
    jnz .valid
    mov ecx, [kernel_sectors]
    add ecx, 10
    jc .valid
    cmp eax, ecx
    jb .failed
.valid:
    clc
    ret
.failed:
    stc
    ret

; ---------------------------------------------------------------------------
; VBE framebuffer setup
; ---------------------------------------------------------------------------

; Fill the version-3 framebuffer record with a linear VBE mode. Prefers
; 1024+ wide 32 bpp, then 800+, then 640+ 32 bpp, then 640+ 24 bpp.
vbe_configure:
    pusha
    push ds
    push es
    push fs
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov fs, ax

    mov dword [VBE_INFO_ADDR], 'VBE2'
    mov ax, 0x4F00
    mov di, VBE_INFO_ADDR
    int 0x10
    VBE_RESET_SEGS
    cmp ax, 0x004F
    je .info_ok
    mov si, msg_vbe_no_info
    call serial_write
    jmp .done
.info_ok:
    cmp dword [VBE_INFO_ADDR], 'VESA'
    je .sig_ok
    mov si, msg_vbe_bad_sig
    call serial_write
    jmp .done
.sig_ok:
    mov eax, [VBE_INFO_ADDR + 14]
    mov [vbe_mode_list], eax

    mov word [vbe_min_width], 1024
    mov byte [vbe_req_bpp], 32
    call vbe_find_mode
    cmp cx, 0xFFFF
    jne .set_mode
    mov word [vbe_min_width], 800
    call vbe_find_mode
    cmp cx, 0xFFFF
    jne .set_mode
    mov word [vbe_min_width], 640
    call vbe_find_mode
    cmp cx, 0xFFFF
    jne .set_mode
    mov byte [vbe_req_bpp], 24
    call vbe_find_mode
    cmp cx, 0xFFFF
    jne .set_mode
    mov si, msg_vbe_no_mode
    call serial_write
    jmp .done

.set_mode:
    mov [vbe_mode_id], cx
    mov ax, 0x4F02
    mov bx, cx
    or bx, VBE_LINEAR_MODE
    int 0x10
    VBE_RESET_SEGS
    cmp ax, 0x004F
    je .mode_ok
    mov si, msg_vbe_set_fail
    call serial_write
    jmp .done
.mode_ok:

    ; Re-read the block: firmware may adjust it when setting the mode.
    mov ax, 0x4F01
    mov cx, [vbe_mode_id]
    mov di, VBE_MODE_ADDR
    int 0x10
    VBE_RESET_SEGS
    cmp ax, 0x004F
    je .block_ok
    mov si, msg_vbe_set_fail
    call serial_write
    jmp .done
.block_ok:
    movzx ebx, word [VBE_MODE_ADDR + 18]   ; XResolution
    movzx edx, word [VBE_MODE_ADDR + 16]   ; BytesPerScanLine
    movzx esi, byte [VBE_MODE_ADDR + 25]   ; BitsPerPixel
    mov eax, ebx
    imul eax, esi
    shr eax, 3
    cmp edx, eax
    jb .done
    mov eax, [VBE_MODE_ADDR + 40]          ; PhysBasePtr
    test eax, eax
    jz .done

    mov [BOOT_PARAMS_ADDR + 72], eax
    mov dword [BOOT_PARAMS_ADDR + 76], 0
    mov [BOOT_PARAMS_ADDR + 80], ebx
    movzx ecx, word [VBE_MODE_ADDR + 20]   ; YResolution
    mov [BOOT_PARAMS_ADDR + 84], ecx
    mov [BOOT_PARAMS_ADDR + 88], edx
    mov al, [VBE_MODE_ADDR + 25]
    mov [BOOT_PARAMS_ADDR + 92], al
    mov byte [BOOT_PARAMS_ADDR + 93], 1
    mov si, msg_vbe_ok
    call serial_write
.done:
    pop fs
    pop es
    pop ds
    popa
    ret

; Scan the VBE mode list for the first linear graphics mode that is at least
; [vbe_min_width] wide, 480 tall, and exactly [vbe_req_bpp] bits per pixel.
; Returns the mode id in CX, or 0xFFFF.
vbe_find_mode:
    pusha
    mov eax, [vbe_mode_list]
    mov [vbe_mode_cursor], eax
.scan:
    mov ax, [vbe_mode_cursor + 2]
    mov fs, ax
    mov si, [vbe_mode_cursor]
    mov ax, fs:[si]
    cmp ax, 0xFFFF
    je .not_found
    mov [vbe_mode_id], ax
    add word [vbe_mode_cursor], 2
    jnc .no_wrap
    add word [vbe_mode_cursor + 2], 0x1000
.no_wrap:
    mov ax, 0x4F01
    mov cx, [vbe_mode_id]
    mov di, VBE_MODE_ADDR
    int 0x10
    VBE_RESET_SEGS
    cmp ax, 0x004F
    jne .next

    ; Require supported + graphics + linear-framebuffer attributes.
    mov ax, [VBE_MODE_ADDR]
    and ax, 0x0091
    cmp ax, 0x0091
    jne .next
    mov al, [VBE_MODE_ADDR + 25]
    cmp al, [vbe_req_bpp]
    jne .next
    mov ax, [VBE_MODE_ADDR + 18]
    cmp ax, [vbe_min_width]
    jb .next
    cmp ax, 4096
    ja .next
    mov ax, [VBE_MODE_ADDR + 20]
    cmp ax, 480
    jb .next
    mov eax, [VBE_MODE_ADDR + 40]
    test eax, eax
    jz .next
    mov cx, [vbe_mode_id]
    jmp .done
.next:
    jmp .scan
.not_found:
    mov cx, 0xFFFF
.done:
    mov [vbe_mode_id], cx
    popa
    mov cx, [vbe_mode_id]
    ret

stage2_hang:
    hlt
    jmp stage2_hang

stage2_boot_drive:     db 0
kernel_sectors:        dd KERNEL_SECTORS
vbe_mode_list:         dd 0
vbe_mode_cursor:       dd 0
vbe_mode_id:           dw 0xFFFF
vbe_min_width:         dw 640
vbe_req_bpp:           db 32
msg_vbe_no_info:       db "[BOOT] VBE controller query failed", 13, 10, 0
msg_vbe_bad_sig:       db "[BOOT] VBE signature mismatch", 13, 10, 0
msg_vbe_no_mode:       db "[BOOT] VBE no linear mode", 13, 10, 0
msg_vbe_set_fail:      db "[BOOT] VBE set mode failed", 13, 10, 0
msg_vbe_ok:            db "[BOOT] VBE mode set", 13, 10, 0
msg_injection_unknown: db "[BOOT] Unknown boot test injection", 13, 10, 0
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
msg_e820_error:        db "[BOOT] E820 map unavailable or malformed", 13, 10, 0
msg_memory_error:      db "[BOOT] Kernel memory is not usable RAM", 13, 10, 0
msg_disk_capacity_error: db "[BOOT] Disk too small or invalid sector size", 13, 10, 0
msg_kernel_signature_error: db "[BOOT] Kernel signature or version is invalid", 13, 10, 0

; Disk address packet for LBA read
align 4
disk_packet:
    db 0x10                ; Packet size (16 bytes)
    db 0                   ; Reserved (0)
    dw KERNEL_SECTORS      ; Number of sectors to read
    dw 0x0000              ; Offset (0x0000)
    dw 0x2000              ; Segment (0x2000, so 0x2000:0x0000 = 0x20000)
    dq 10                  ; Starting LBA sector (sector 10)

align 4
edd_parameters:
    dw 0x1E
    times 28 db 0

; ========== 32-bit Protected Mode ==========
BITS 32

; The BIOS stage loads the kernel into a 512 KiB staging window starting at
; 0x20000. The window ends at the 0xA0000 legacy VGA/ROM hole, which is not
; ordinary RAM, so anything larger cannot be staged and copied from real mode.
%if KERNEL_BYTES > 0x80000
%error "kernel image exceeds the 512 KiB BIOS staging window below 0xA0000"
%endif

protected_mode_start:
    cld
    ; Immediately set up data segments to avoid #GP on memory ops
    mov ax, DATA_SEG
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax

    ; Keep the temporary stack below the staging window (0x20000) so boot-time
    ; pushes can never overwrite the loaded kernel image.
    mov esp, 0x7C00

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

    ; Copy the staged kernel to 1 MiB before programming the page tables.
    ; The page-table area at 0x70000 overlaps the staging buffer, so the copy
    ; has to happen first or the image is silently corrupted for kernels that
    ; grow past 0x50000 bytes.
    mov esi, 0x20000
    mov edi, 0x100000
    mov ecx, KERNEL_BYTES
    rep movsb

    ; Setup paging for long mode
    call setup_page_tables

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
    mov ecx, 0x6000 / 4    ; Clear 24KB (PML4, PDPT, and four page directories)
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

    ; Map the first 4 GiB through four page directories using 2 MiB pages.
    mov dword [0x71000], 0x72003
    mov dword [0x71004], 0
    mov dword [0x71008], 0x73003
    mov dword [0x7100C], 0
    mov dword [0x71010], 0x74003
    mov dword [0x71014], 0
    mov dword [0x71018], 0x75003
    mov dword [0x7101C], 0

    mov edi, 0x72000
    mov ebx, 0
    mov ecx, 2048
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
    ; Pass the low-memory boot contract in RDI.
    mov edi, BOOT_PARAMS_ADDR
    mov rax, KERNEL_ENTRY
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

; Stage 1 loads exactly 8 sectors of stage 2. Fail the build rather than boot a
; truncated stage 2 if the payload outgrows that window.
%if (($-$$) - 512) > (8 * 512)
%error "stage 2 exceeds the 8 sectors loaded by stage 1"
%endif
