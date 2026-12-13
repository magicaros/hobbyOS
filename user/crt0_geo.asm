; Copyright (C) 2026 Benoit Colson
; SPDX-License-Identifier: GPL-3.0-or-later
;
; Compact MZ startup for native hobbyOS .GEO applications running inside
; resident GEOS.EXE's fixed-segment task slot (Cooperative Task Switcher).
;
; If launched directly from the text shell without GEOS.EXE resident,
; app_main() detects geos_api_connect() == NULL, prints a message, and exits.

[BITS 16]
CPU 8086

extern _app_main

group DGROUP _DATA CONST _BSS STACK

section _TEXT class=CODE

global _ustart
global _cstart_
_ustart:
_cstart_:
    cld
    ; ES = psp_seg (set by GEOS.EXE MZ loader or kernel loader)
    mov ax, DGROUP
    mov ds, ax
    mov ss, ax
    mov sp, stack_top

    ; Copy command-line args from PSP:0x0080 into DGROUP:__user_args
    xor ch, ch
    mov cl, [es:0x0080]
    mov si, 0x0081
    mov di, __user_args
    jcxz .no_args
.copy_args:
    mov al, [es:si]
    inc si
    mov [di], al
    inc di
    loop .copy_args
.no_args:
    mov byte [di], 0

    call far _app_main
    ; If app_main returns without calling g_api->app_exit, fall back to SYS_EXIT
    mov ah, 0x00
    int 0x21
.hang:
    hlt
    jmp .hang

section _DATA class=DATA align=16
    dw 0x0000               ; DGROUP:0x0000
    dw 0x4248               ; DGROUP:0x0002 = 'HB' compact args signature
    dw __user_args          ; DGROUP:0x0004 = near offset of args buffer
__user_args:
    times 256 db 0

section CONST class=CONST
section _BSS class=BSS

section STACK class=STACK
stack_bottom:
    resb 4096
stack_top:
