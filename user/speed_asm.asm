; Copyright (C) 2026 Benoit Colson
; SPDX-License-Identifier: GPL-3.0-or-later
;
; This program is free software: you can redistribute it and/or modify
; it under the terms of the GNU General Public License as published by
; the Free Software Foundation, either version 3 of the License, or
; (at your option) any later version.
;
; Pure 8086/8087 benchmark kernels for /BIN/SPEED.BIN.

[BITS 16]
CPU 8086

global _speed_get_tick
global _speed_cpu_step
global _speed_fpu_step
global _speed_mem_copy
global _speed_vram_fill

section _DATA class=DATA

fpu_val_a: dq 1.23456789012345
fpu_val_b: dq 2.71828182845904
fpu_val_c: dq 3.14159265358979
fpu_val_d: dq 1.41421356237309
fpu_tmp:   dq 0.0

section _TEXT class=CODE

; uint16_t speed_get_tick(void);
; Reads BIOS 18.2 Hz tick counter low word at 0040:006C.
_speed_get_tick:
    push es
    mov ax, 0x0040
    mov es, ax
    mov ax, [es:0x006C]
    pop es
    ret

; void speed_cpu_step(void);
; Balanced 8086 integer workload: 64 iterations of ALU, shifts,
; memory R/W, conditional branch, 16-bit MUL, and 16-bit DIV.
_speed_cpu_step:
    push bp
    mov bp, sp
    sub sp, 4                   ; [bp-2], [bp-4] scratch words on stack
    push bx
    push si
    push di

    mov word [bp-2], 0x1357
    mov word [bp-4], 0x2468
    mov ax, 0x5A3C
    mov bx, 0x1235
    mov si, 0x001D
    mov cx, 64

.cpu_loop:
    add ax, bx
    xor bx, [bp-2]
    sub bx, si
    shl ax, 1
    ror bx, 1
    or  ax, 0x0005
    and bx, 0x7FFF
    add [bp-2], ax
    mov di, [bp-4]
    xor di, bx
    mov [bp-4], di

    ; Conditional branch
    test al, 1
    jz .cpu_even
    inc si
    jmp short .cpu_math
.cpu_even:
    add si, 3

.cpu_math:
    ; 16-bit unsigned multiply
    push cx
    mov cx, ax
    mov ax, bx
    or  ax, 0x0001
    mul si                      ; DX:AX = AX * SI
    add ax, dx

    ; 16-bit unsigned divide (safe divisor in [3..258], quotient fits 16-bit)
    xor dx, dx
    mov di, si
    and di, 0x00FF
    add di, 3
    div di                      ; AX = quotient, DX = remainder
    xor ax, cx
    add bx, dx
    pop cx

    loop .cpu_loop

    pop di
    pop si
    pop bx
    mov sp, bp
    pop bp
    ret

; void speed_fpu_step(void);
; 8087 double-precision workload: 32 iterations * 4 FLOPs = 128 FLOPs/call.
; Caller MUST verify os_fpu_present() before calling!
_speed_fpu_step:
    push bp
    mov bp, sp
    push cx

    fninit
    mov cx, 32
.fpu_loop:
    fld qword [fpu_val_a]
    fmul qword [fpu_val_b]
    fadd qword [fpu_val_c]
    fdiv qword [fpu_val_d]
    fsqrt
    fstp qword [fpu_tmp]
    loop .fpu_loop
    fwait

    pop cx
    pop bp
    ret

; void speed_mem_copy(uint16_t dst_seg, uint16_t src_seg, uint16_t words);
; Copies `words` 16-bit words from src_seg:0000 to dst_seg:0000.
_speed_mem_copy:
    push bp
    mov bp, sp
    push ds
    push es
    push si
    push di

    mov es, [bp+4]              ; dst_seg
    mov ds, [bp+6]              ; src_seg
    mov cx, [bp+8]              ; words
    xor si, si
    xor di, di
    cld
    rep movsw

    pop di
    pop si
    pop es
    pop ds
    pop bp
    ret

; void speed_vram_fill(uint16_t seg, uint16_t off, uint16_t words, uint16_t fill_word);
; Fills `words` 16-bit words at seg:off with fill_word.
_speed_vram_fill:
    push bp
    mov bp, sp
    push es
    push di

    mov es, [bp+4]              ; seg
    mov di, [bp+6]              ; off
    mov cx, [bp+8]              ; words
    mov ax, [bp+10]             ; fill_word
    cld
    rep stosw

    pop di
    pop es
    pop bp
    ret
