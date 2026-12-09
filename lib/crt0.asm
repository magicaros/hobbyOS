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

    ; Tokenize DS:FF00 command line into argc/argv (cdecl: supports both main() and main(argc, argv))
    mov si, 0xFF00
    mov di, _crt_argbuf
    mov bx, _crt_argv
    mov word [bx], _crt_arg0
    add bx, 2
    mov cx, 1               ; argc = 1 (argv[0] = "")
.arg_skip:
    mov al, [si]
    test al, al
    jz .arg_done
    cmp al, ' '
    je .arg_ws
    cmp al, 9
    je .arg_ws
    cmp cx, 15
    jae .arg_done
    mov [bx], di
    add bx, 2
    inc cx
.arg_tok:
    mov al, [si]
    test al, al
    jz .arg_endtok
    cmp al, ' '
    je .arg_endtok
    cmp al, 9
    je .arg_endtok
    mov [di], al
    inc si
    inc di
    jmp .arg_tok
.arg_endtok:
    mov byte [di], 0
    inc di
    jmp .arg_skip
.arg_ws:
    inc si
    jmp .arg_skip
.arg_done:
    mov word [bx], 0        ; argv[argc] = NULL
    mov ax, _crt_argv
    push ax
    push cx
    call _main
    add sp, 4
    mov ah, 0x00        ; SYS_EXIT (AL = return code)
    int 0x21
.hang:
    hlt
    jmp .hang

section .bss
_crt_arg0:   resb 2
_crt_argv:   resw 16
_crt_argbuf: resb 128
