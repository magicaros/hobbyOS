; Copyright (C) 2026 Benoit Colson
; SPDX-License-Identifier: GPL-3.0-or-later
;
; hobbyOS Native 8086 32-bit Integer Runtime Library (RT86.LIB) for CC.EXE.
; Pure Intel 8086/8088 (no 186+/386+ instructions).
; Split into per-unit archive members via '; === MEMBER: <name> ==='.
; Register ABI for helpers:
;   LHS in DX:AX (high:low), RHS in CX:BX (high:low) -> Result in DX:AX
;   Shifts: value in DX:AX, count in CL -> Result in DX:AX
;   Preserves BP, SI, DI.

; === MEMBER: L32_MUL ===
global __l32_mul
section .text
; __l32_mul: DX:AX = DX:AX * CX:BX (low 32 bits of product)
; (ah*2^16 + al) * (bh*2^16 + bl) mod 2^32 = al*bl + ((al*bh + ah*bl) << 16)
__l32_mul:
    push si
    push di
    mov si, ax          ; si = al
    mov di, dx          ; di = ah
    ; low*low -> DX:AX
    mul bx              ; DX:AX = al * bl
    push dx             ; save high word of al*bl
    push ax             ; save low word of al*bl
    ; al * bh
    mov ax, si
    mul cx              ; AX = low(al * bh)
    mov cx, ax          ; cx = al * bh
    ; ah * bl
    mov ax, di
    mul bx              ; AX = low(ah * bl)
    add cx, ax          ; cx = al*bh + ah*bl
    pop ax              ; restore low result
    pop dx              ; restore high(al*bl)
    add dx, cx          ; DX:AX = full 32-bit product
    pop di
    pop si
    ret

; === MEMBER: L32_UDIV ===
global __udiv32_core
global __l32_udiv
global __l32_umod
section .text
; Internal unsigned 32/32 restoring division:
;   Input:  DX:AX = dividend, CX:BX = divisor
;   Output: DX:AX = quotient, CX:BX = remainder
__udiv32_core:
    push si
    push di
    push bp
    ; Check divisor == 0
    mov si, cx
    or  si, bx
    jnz .nz
    xor ax, ax
    xor dx, dx
    xor bx, bx
    xor cx, cx
    jmp .done
.nz:
    mov bp, sp
    push bx             ; [bp-2] divisor lo
    push cx             ; [bp-4] divisor hi
    xor si, si          ; rem lo = 0
    xor di, di          ; rem hi = 0
    mov cx, 32
.loop:
    shl ax, 1
    rcl dx, 1
    rcl si, 1
    rcl di, 1
    cmp di, [bp - 4]
    jb  .no_sub
    ja  .do_sub
    cmp si, [bp - 2]
    jb  .no_sub
.do_sub:
    sub si, [bp - 2]
    sbb di, [bp - 4]
    or  ax, 1           ; set quotient bit 0
.no_sub:
    loop .loop
    mov bx, si          ; remainder lo
    mov cx, di          ; remainder hi
    mov sp, bp
.done:
    pop bp
    pop di
    pop si
    ret

; Unsigned 32-bit divide: DX:AX = DX:AX / CX:BX
__l32_udiv:
    call __udiv32_core
    ret

; Unsigned 32-bit modulo: DX:AX = DX:AX % CX:BX
__l32_umod:
    call __udiv32_core
    mov ax, bx
    mov dx, cx
    ret

; === MEMBER: L32_SDIV ===
extern __udiv32_core
global __l32_div
global __l32_mod
section .text
_neg_dxax:
    neg dx
    neg ax
    sbb dx, 0
    ret

_neg_cxbx:
    neg cx
    neg bx
    sbb cx, 0
    ret

; Signed 32-bit divide: DX:AX = DX:AX / CX:BX
__l32_div:
    push si
    xor si, si          ; sign flag in SI
    test dx, dx
    jns .d_pos1
    call _neg_dxax
    xor si, 1
.d_pos1:
    test cx, cx
    jns .d_pos2
    call _neg_cxbx
    xor si, 1
.d_pos2:
    call __udiv32_core
    test si, si
    jz .d_done
    call _neg_dxax
.d_done:
    pop si
    ret

; Signed 32-bit modulo: DX:AX = DX:AX % CX:BX (sign matches dividend)
__l32_mod:
    push si
    xor si, si
    test dx, dx
    jns .m_pos1
    call _neg_dxax
    mov si, 1
.m_pos1:
    test cx, cx
    jns .m_pos2
    call _neg_cxbx
.m_pos2:
    call __udiv32_core
    mov ax, bx
    mov dx, cx
    test si, si
    jz .m_done
    call _neg_dxax
.m_done:
    pop si
    ret

; === MEMBER: L32_SHL ===
global __l32_shl
section .text
__l32_shl:
    and cl, 31
    jz .shl_done
.shl_lp:
    shl ax, 1
    rcl dx, 1
    dec cl
    jnz .shl_lp
.shl_done:
    ret

; === MEMBER: L32_SHR ===
global __l32_shr
section .text
__l32_shr:
    and cl, 31
    jz .shr_done
.shr_lp:
    sar dx, 1
    rcr ax, 1
    dec cl
    jnz .shr_lp
.shr_done:
    ret

; === MEMBER: L32_USHR ===
global __l32_ushr
section .text
__l32_ushr:
    and cl, 31
    jz .ushr_done
.ushr_lp:
    shr dx, 1
    rcr ax, 1
    dec cl
    jnz .ushr_lp
.ushr_done:
    ret
