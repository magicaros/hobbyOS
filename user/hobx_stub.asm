; Copyright (C) 2026 Benoit Colson
; SPDX-License-Identifier: GPL-3.0-or-later
;
; Real-Mode 8086 MZ Stub for HOBX 16-bit NE Protected-Mode Executables.
; Assemble with: nasm -f bin -DAPP_NAME='"PMTEST.EXE"' user/hobx_stub.asm -o build/pmtest_stub.exe
; Attached to NE binaries via: wlink format os2 ... option stub=build/pmtest_stub.exe

[BITS 16]
CPU 8086

%ifndef APP_NAME
%define APP_NAME "APP.EXE"
%endif

; 64-byte MS-DOS MZ Header (e_cparhdr = 4, total size = 512 bytes)
mz_header:
    dw 0x5A4D               ; e_magic ('MZ')
    dw 0                    ; e_cblp (0 => exact multiple of 512 bytes)
    dw 1                    ; e_cp (1 * 512 = 512 bytes)
    dw 0                    ; e_crlc (0 relocations)
    dw 4                    ; e_cparhdr (64 bytes)
    dw 0x0040               ; e_minalloc (1 KB BSS/stack)
    dw 0xFFFF               ; e_maxalloc
    dw 0                    ; e_ss (same segment as code)
    dw 0x0400               ; e_sp (stack top at 1024)
    dw 0                    ; e_csum
    dw 0                    ; e_ip (entry at offset 0 of image)
    dw 0                    ; e_cs
    dw 0x0040               ; e_lfarlc (>= 0x40 required for NE executables)
    dw 0                    ; e_ovno
    times 4 dw 0            ; e_res
    dw 0                    ; e_oemid
    dw 0                    ; e_oeminfo
    times 10 dw 0           ; e_res2
    dd 0                    ; e_lfanew (patched by wlink when attaching NE)

; Image starts at file offset 0x40 (loaded at load_seg:0x0000)
img_start:
    cld
    ; ES = psp_seg from hobbyOS MZ loader
    mov ax, cs
    mov ds, ax

    ; MS-DOS safety guard (INT 0x21 AX=0x3000 -> AL>=2 on MS-DOS, 0 on hobbyOS)
    xor bx, bx
    mov ax, 0x3000
    int 0x21
    test al, al
    jz .on_hobbyos

    mov dx, msg_dos - img_start
    mov ah, 0x09
    int 0x21
    mov ax, 0x4C01
    int 0x21

.on_hobbyos:
    ; Check CPU type (SYS_CPU_TYPE = 0x0B; CPU_TYPE_80286 = 6)
    mov ah, 0x0B
    int 0x21
    cmp al, 6
    jae .is_286

    mov bx, msg_need_286 - img_start
    mov ah, 0x02            ; SYS_PUTS (DS:BX)
    int 0x21
    mov ax, 0x0001          ; SYS_EXIT (AL=1)
    int 0x21

.is_286:
    ; Build command line "<APP_NAME> <original_args>" in DS:cmdline_buf
    ; (cmdline_buf lives in BSS at offset 0x0200, safely above the 448-byte image)
    mov si, str_app_name - img_start
    mov di, 0x0200
.copy_name:
    mov al, [si]
    test al, al
    jz .name_done
    mov [di], al
    inc si
    inc di
    jmp .copy_name
.name_done:
    xor ch, ch
    mov cl, [es:0x0080]     ; original arg length from PSP
    jcxz .args_done
    mov byte [di], ' '
    inc di
    mov si, 0x0081
.copy_args:
    mov al, [es:si]
    inc si
    mov [di], al
    inc di
    loop .copy_args
.args_done:
    mov byte [di], 0

    ; Shrink MCB down to 0x60 paragraphs (1,536 bytes: PSP + image + cmdline + stack)
    mov bx, es              ; BX = psp_seg
    mov cx, 0x0060
    mov ah, 0x33            ; SYS_MEM_RESIZE
    int 0x21

    ; Execute /BIN/HOBX.EXE (SYS_EXEC = 0x20, DS:BX = path, ES:DI = args)
    push ds
    pop es
    mov bx, str_hobx - img_start
    mov di, 0x0200
    mov ah, 0x20
    int 0x21

    ; Exit with child's return code in AL
    mov ah, 0x00
    int 0x21
.hang:
    hlt
    jmp .hang

str_hobx:     db "/BIN/HOBX.EXE", 0
str_app_name: db APP_NAME, 0
msg_need_286: db "This program requires an 80286 or higher CPU.", 0x0D, 0x0A, 0
msg_dos:      db "This program requires hobbyOS.", 0x0D, 0x0A, "$"

; Pad image to 448 bytes (total file size = 64 + 448 = 512 bytes)
times (448 - ($ - img_start)) db 0
