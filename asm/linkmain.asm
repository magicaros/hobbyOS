; Copyright (C) 2026 Benoit Colson
; SPDX-License-Identifier: GPL-3.0-or-later
;
; Multi-module flat .BIN / .EXE linker sample:
;   asm -f obj /ASM/LINKMAIN.ASM -o /LINKMAIN.O
;   asm -f obj /ASM/LINKLIB.ASM  -o /LINKLIB.O
;   ld  -v -f bin /LINKMAIN.O /LINKLIB.O -o /LINKED.BIN

[BITS 16]
CPU 8086

extern _puts
extern _add_vals
global _start

section .text
_start:
    mov ax, ss
    mov ds, ax
    mov es, ax

    mov bx, msg_hdr
    call _puts

    mov ax, [val_a]
    mov bx, [val_b]
    call _add_vals
    mov [result_bss], ax

    cmp word [result_bss], 42
    jne .fail

    mov bx, msg_pass
    call _puts
    xor al, al
    jmp .exit

.fail:
    mov bx, msg_fail
    call _puts
    mov al, 1

.exit:
    mov ah, 0x00        ; SYS_EXIT
    int 0x21

section .data
msg_hdr:  db "LD.EXE multi-module link test: ", 0
msg_pass: db "PASS (42)", 10, 0
msg_fail: db "FAIL", 10, 0
val_a:    dw 17
val_b:    dw 25

section .bss
result_bss: resw 1
