; Copyright (C) 2026 Benoit Colson
; SPDX-License-Identifier: GPL-3.0-or-later
;
; User-space C runtime entry point for hobbyOS MS-DOS MZ executables (Medium Model).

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
    ; ES is psp_seg from the loader
    mov ax, DGROUP
    mov ds, ax
    mov ss, ax
    mov sp, stack_top

    ; Check if running on real MS-DOS instead of hobbyOS
    xor bx, bx
    mov ax, 0x3000
    int 0x21
    test al, al             ; On MS-DOS, AL >= 2 (DOS version); on hobbyOS, AX == 0
    jz .on_hobbyos

    ; We are running under real MS-DOS! Exit gracefully with a warning message.
    mov dx, msg_not_dos
    mov ah, 0x09            ; MS-DOS Print String (DS:DX, '$'-terminated)
    int 0x21
    mov ax, 0x4C01          ; MS-DOS Terminate Process (Exit Code 1)
    int 0x21

.on_hobbyos:
    ; Copy command-line args from PSP:0x0080 into DGROUP:__user_args
    ; (also exposed via the 'HB' header at DGROUP:0x0002 for SYS_GET_ARGS)
    xor ch, ch
    mov cl, [es:0x0080]     ; length of args
    mov si, 0x0081          ; source in ES:0x0081
    mov di, __user_args     ; dest in DS:__user_args
    jcxz .no_args
.copy_args:
    mov al, [es:si]
    inc si
    mov [di], al
    inc di
    loop .copy_args
.no_args:
    mov byte [di], 0        ; null-terminate

    ; Shrink MCB allocation from full 64 KB DGROUP down to actual stack_top
    ; new_paras = (DGROUP - psp_seg) + ((stack_top + 15) >> 4)
    mov ax, stack_top
    add ax, 15
    jc  .skip_shrink        ; DGROUP already ~64 KB
    mov cl, 4
    shr ax, cl
    mov bx, es              ; BX = psp_seg (process MCB segment)
    mov cx, ds
    sub cx, bx              ; CX = DGROUP - psp_seg (PSP + CODE paragraphs)
    add cx, ax              ; CX = total paragraphs needed
    mov ah, 0x33            ; SYS_MEM_RESIZE
    int 0x21
.skip_shrink:

    call far _app_main
    mov ah, 0x00        ; SYS_EXIT (AL = return code from app_main)
    int 0x21
.hang:
    hlt
    jmp .hang

section _DATA class=DATA align=16
    dw 0x0000               ; DGROUP:0x0000 (keep near NULL unused)
    dw 0x4248               ; DGROUP:0x0002 = 'HB' compact MZ args signature
    dw __user_args          ; DGROUP:0x0004 = near offset of 256-byte args buffer
__user_args:
    times 256 db 0

section CONST class=CONST
msg_not_dos:
    db "This program requires hobbyOS.", 0x0D, 0x0A, "$"

section _BSS class=BSS

section STACK class=STACK
stack_bottom:
    resb 8192
stack_top:
