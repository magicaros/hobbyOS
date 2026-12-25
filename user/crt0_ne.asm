; Copyright (C) 2026 Benoit Colson
; SPDX-License-Identifier: GPL-3.0-or-later
;
; Ring 3 C runtime entry point for HOBX 16-bit NE executables (Medium Model -2 -mm).

[BITS 16]
CPU 286

extern _app_main

group DGROUP _DATA CONST _BSS STACK

section _TEXT class=CODE

global _nestart
global _cstart_
_nestart:
_cstart_:
    cld
    ; HOBX loads DS = SS = DGROUP (autodata selector), SP = top of stack
    call far _app_main
    mov ah, 0x00            ; SYS_EXIT (AL = return code)
    int 0x21
.hang:
    jmp .hang

section _DATA class=DATA align=16
    dw 0x0000               ; keep near NULL unused

section CONST class=CONST
section _BSS class=BSS
section STACK class=STACK
    resb 4096
