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
