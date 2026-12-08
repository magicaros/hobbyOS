; Copyright (C) 2026 Benoit Colson
; SPDX-License-Identifier: GPL-3.0-or-later
;
; Native hobbyOS C Runtime Startup (CRT0.O) for CC.EXE + LD.EXE.
; Works identically for both flat -f bin and small-model MZ -f exe targets.

[BITS 16]
CPU 8086

extern _main
extern __bss_start
extern __bss_end
global _start

section .text
_start:
    cld
    mov ax, ss
    mov ds, ax

    ; If launched as MZ .EXE (CS != SS), ES is PSP segment: copy args ES:0080 -> DS:FF00
    mov bx, cs
    cmp ax, bx
    je .args_done
    xor ch, ch
    mov cl, [es:0x0080]
    mov si, 0x0081
    mov di, 0xFF00
    jcxz .args_term
.copy_args:
    mov al, [es:si]
    inc si
    mov [di], al
    inc di
    loop .copy_args
.args_term:
    mov byte [di], 0
.args_done:
    mov ax, ss
    mov es, ax

    ; Zero .bss section (__bss_start .. __bss_end)
    mov di, __bss_start
    mov cx, __bss_end
    sub cx, di
    jz .bss_done
    xor al, al
    rep stosb
.bss_done:

    call _main
    mov ah, 0x00        ; SYS_EXIT (AL = return code)
    int 0x21
.hang:
    hlt
    jmp .hang
