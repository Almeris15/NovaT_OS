BITS 16
ORG 0x7C00

start:
    ; Clear screen (mode 3)
    mov ax, 0x0003
    int 0x10

    mov si, msg
.print_char:
    lodsb                  ; AL = [SI], SI++
    or  al, al             ; End of string?
    jz  .done
    mov ah, 0x0E           ; Teletype output
    mov bh, 0x00           ; Page 0
    mov bl, 0x07           ; Light gray on black
    int 0x10
    jmp .print_char

.done:
hang:
    hlt
    jmp hang

msg: db "NovaT OS bootloader: Hello from MBR!", 0

times 510-($-$$) db 0
dw 0xAA55