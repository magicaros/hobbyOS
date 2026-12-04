; Multi-section HOBO v1 relocatable object test (.text, .data, .bss, global, extern)
[BITS 16]
CPU 8086

extern _os_puts
global _entry
global _counter

section .text
_entry:
    mov ax, msg
    push ax
    call _os_puts
    add sp, 2
    inc word [_counter]
    mov ax, [_counter]
    ret

section .data
msg:      db "Relocatable HOBO object!", 10, 0
_counter: dw 42

section .bss
scratch:  resb 64
