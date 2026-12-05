; Copyright (C) 2026 Benoit Colson
; SPDX-License-Identifier: GPL-3.0-or-later
;
; Multi-module MZ .EXE linker sample (tests separate DGROUP + SEG16 MZ fixup):
;   asm -f obj /ASM/EXETEST.ASM -o /EXETEST.O
;   asm -f obj /ASM/LINKLIB.ASM -o /LINKLIB.O
;   ld  -v -f exe /EXETEST.O /LINKLIB.O -o /EXETEST.EXE

[BITS 16]
CPU 8086

extern _far_puts
extern _add_vals
global _start

section .text
_start:
    mov ax, ss
    mov ds, ax
    mov es, ax

    mov bx, msg_hdr
    call far _far_puts

    mov ax, [val_a]
    mov bx, [val_b]
    call _add_vals
    mov [result_bss], ax

    cmp word [result_bss], 100
    jne .fail

    mov bx, msg_pass
    call far _far_puts
    xor al, al
    jmp .exit

.fail:
    mov bx, msg_fail
    call far _far_puts
    mov al, 1

.exit:
    mov ah, 0x00        ; SYS_EXIT
    int 0x21

section .data
msg_hdr:  db "LD.EXE MZ .EXE far-reloc test: ", 0
msg_pass: db "PASS (100)", 10, 0
msg_fail: db "FAIL", 10, 0
val_a:    dw 63
val_b:    dw 37

section .bss
result_bss: resw 1
