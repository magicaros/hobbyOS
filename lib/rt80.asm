; Copyright (C) 2026 Benoit Colson
; SPDX-License-Identifier: GPL-3.0-or-later
;
; Native Intel 8080 Runtime Library (RT80.LIB) for CC.EXE -m80 + ASM80.EXE.
; Split into per-unit HLIB members via tools/hlib.py build-lib.

; === MEMBER: R80_ALU ===
global __sub16
global __neg16
global __and16
global __or16
global __xor16
global __cmp16_u
global __cmp16_s
section .text

; HL = HL - DE
__sub16:
    mov a, l
    sub e
    mov l, a
    mov a, h
    sbb d
    mov h, a
    ret

; HL = -HL
__neg16:
    xra a
    sub l
    mov l, a
    mvi a, 0
    sbb h
    mov h, a
    ret

; HL = HL & DE
__and16:
    mov a, l
    ana e
    mov l, a
    mov a, h
    ana d
    mov h, a
    ret

; HL = HL | DE
__or16:
    mov a, l
    ora e
    mov l, a
    mov a, h
    ora d
    mov h, a
    ret

; HL = HL ^ DE
__xor16:
    mov a, l
    xra e
    mov l, a
    mov a, h
    xra d
    mov h, a
    ret

; Unsigned compare HL vs DE: sets Z if HL==DE, C if HL<DE
__cmp16_u:
    mov a, h
    cmp d
    rnz
    mov a, l
    cmp e
    ret

; Signed compare HL vs DE: sets Z if HL==DE, C if HL<DE (signed)
__cmp16_s:
    mov a, h
    xri 0x80
    mov b, a
    mov a, d
    xri 0x80
    cmp b
    jz .cs_lo
    ; We want C=1 iff (H^80) < (D^80); currently CMP B computed (D^80)-(H^80)
    ; Flip: do B - (D^80)
    mov c, a
    mov a, b
    cmp c
    ret
.cs_lo:
    mov a, l
    cmp e
    ret

; === MEMBER: R80_SHF ===
global __shl16
global __shr16
global __ushr16
section .text

; HL = HL << E
__shl16:
    mov a, e
    ani 15
    rz
    mov b, a
.shl_lp:
    dad h
    dcr b
    jnz .shl_lp
    ret

; HL = HL >> E (arithmetic signed)
__shr16:
    mov a, e
    ani 15
    rz
    mov b, a
.shr_lp:
    mov a, h
    ral                 ; C = sign bit
    mov a, h
    rar
    mov h, a
    mov a, l
    rar
    mov l, a
    dcr b
    jnz .shr_lp
    ret

; HL = HL >> E (logical unsigned)
__ushr16:
    mov a, e
    ani 15
    rz
    mov b, a
.ushr_lp:
    ora a               ; C = 0
    mov a, h
    rar
    mov h, a
    mov a, l
    rar
    mov l, a
    dcr b
    jnz .ushr_lp
    ret

; === MEMBER: R80_MUL ===
global __mul16
section .text

; HL = HL * DE (16x16 -> 16)
__mul16:
    mov b, h
    mov c, l            ; BC = multiplier
    lxi h, 0            ; HL = product
    mvi a, 16
.m16_lp:
    dad h               ; product <<= 1
    push psw
    mov a, c
    ral
    mov c, a
    mov a, b
    ral
    mov b, a
    jnc .m16_no
    dad d
.m16_no:
    pop psw
    dcr a
    jnz .m16_lp
    ret

; === MEMBER: R80_DIV ===
global __udiv16
global __umod16
global __sdiv16
global __smod16
section .text

; Core unsigned 16/16: dividend=HL, divisor=DE -> quotient=HL, remainder=BC
__udiv16_core:
    mov a, d
    ora e
    jnz .ud_ok
    lxi h, 0
    lxi b, 0
    ret
.ud_ok:
    lxi b, 0            ; BC = remainder
    mvi a, 16
.ud_lp:
    push psw
    dad h               ; shift dividend left, MSB -> C
    mov a, c
    ral
    mov c, a
    mov a, b
    ral
    mov b, a
    ; Try BC - DE
    mov a, c
    sub e
    push psw            ; save low diff & borrow
    mov a, b
    sbb d
    jc .ud_nobit
    mov b, a
    pop psw
    mov c, a
    inx h               ; set quotient bit 0
    jmp .ud_next
.ud_nobit:
    pop psw
.ud_next:
    pop psw
    dcr a
    jnz .ud_lp
    ret

__udiv16:
    call __udiv16_core
    ret

__umod16:
    call __udiv16_core
    mov h, b
    mov l, c
    ret

; Signed 16/16: HL = HL / DE
__sdiv16:
    mov a, h
    xra d
    push psw            ; sign of quotient in bit 7
    mov a, h
    ora a
    jp .sd_p1
    xra a
    sub l
    mov l, a
    mvi a, 0
    sbb h
    mov h, a
.sd_p1:
    mov a, d
    ora a
    jp .sd_p2
    xra a
    sub e
    mov e, a
    mvi a, 0
    sbb d
    mov d, a
.sd_p2:
    call __udiv16_core
    pop psw
    ora a
    rp
    xra a
    sub l
    mov l, a
    mvi a, 0
    sbb h
    mov h, a
    ret

; Signed 16%16: HL = HL % DE (sign matches dividend)
__smod16:
    mov a, h
    push psw            ; sign of dividend in bit 7
    ora a
    jp .sm_p1
    xra a
    sub l
    mov l, a
    mvi a, 0
    sbb h
    mov h, a
.sm_p1:
    mov a, d
    ora a
    jp .sm_p2
    xra a
    sub e
    mov e, a
    mvi a, 0
    sbb d
    mov d, a
.sm_p2:
    call __udiv16_core
    mov h, b
    mov l, c
    pop psw
    ora a
    rp
    xra a
    sub l
    mov l, a
    mvi a, 0
    sbb h
    mov h, a
    ret

; === MEMBER: R80_L32 ===
global __l32_add
global __l32_sub
global __l32_neg
global __l32_and
global __l32_or
global __l32_xor
global __l32_shl
global __l32_shr
global __l32_ushr
global __l32_cmp_u
global __l32_cmp_s
global __l32_a
global __l32_b
section .text

; 32-bit binary ops use static scratch __l32_a (LHS, 4B) and __l32_b (RHS, 4B)
; Result returned in DE:HL (DE=hi, HL=lo).

__l32_add:
    lhld __l32_a
    xchg
    lhld __l32_b
    dad d               ; HL = lo_a + lo_b, C = carry
    push h
    lhld __l32_a + 2
    xchg
    lhld __l32_b + 2
    jnc .la_nc
    inx h
.la_nc:
    dad d
    xchg                ; DE = hi
    pop h               ; HL = lo
    ret

__l32_sub:
    lxi h, __l32_a
    lxi d, __l32_b
    ldax d
    mov b, a
    mov a, m
    sub b
    mov m, a
    inx h
    inx d
    ldax d
    mov b, a
    mov a, m
    sbb b
    mov m, a
    inx h
    inx d
    ldax d
    mov b, a
    mov a, m
    sbb b
    mov m, a
    inx h
    inx d
    ldax d
    mov b, a
    mov a, m
    sbb b
    mov m, a
    lhld __l32_a + 2
    xchg
    lhld __l32_a
    ret

; Negate DE:HL -> DE:HL
__l32_neg:
    xra a
    sub l
    mov l, a
    mvi a, 0
    sbb h
    mov h, a
    mvi a, 0
    sbb e
    mov e, a
    mvi a, 0
    sbb d
    mov d, a
    ret

__l32_and:
    lxi h, __l32_a
    lxi d, __l32_b
    ldax d
    ana m
    mov m, a
    inx h
    inx d
    ldax d
    ana m
    mov m, a
    inx h
    inx d
    ldax d
    ana m
    mov m, a
    inx h
    inx d
    ldax d
    ana m
    mov m, a
    lhld __l32_a + 2
    xchg
    lhld __l32_a
    ret

__l32_or:
    lxi h, __l32_a
    lxi d, __l32_b
    ldax d
    ora m
    mov m, a
    inx h
    inx d
    ldax d
    ora m
    mov m, a
    inx h
    inx d
    ldax d
    ora m
    mov m, a
    inx h
    inx d
    ldax d
    ora m
    mov m, a
    lhld __l32_a + 2
    xchg
    lhld __l32_a
    ret

__l32_xor:
    lxi h, __l32_a
    lxi d, __l32_b
    ldax d
    xra m
    mov m, a
    inx h
    inx d
    ldax d
    xra m
    mov m, a
    inx h
    inx d
    ldax d
    xra m
    mov m, a
    inx h
    inx d
    ldax d
    xra m
    mov m, a
    lhld __l32_a + 2
    xchg
    lhld __l32_a
    ret

; DE:HL <<= C
__l32_shl:
    mov a, c
    ani 31
    rz
    mov b, a
.lshl_lp:
    dad h
    mov a, e
    ral
    mov e, a
    mov a, d
    ral
    mov d, a
    dcr b
    jnz .lshl_lp
    ret

; DE:HL >>= C (signed)
__l32_shr:
    mov a, c
    ani 31
    rz
    mov b, a
.lshr_lp:
    mov a, d
    ral
    mov a, d
    rar
    mov d, a
    mov a, e
    rar
    mov e, a
    mov a, h
    rar
    mov h, a
    mov a, l
    rar
    mov l, a
    dcr b
    jnz .lshr_lp
    ret

; DE:HL >>= C (unsigned)
__l32_ushr:
    mov a, c
    ani 31
    rz
    mov b, a
.lushr_lp:
    ora a
    mov a, d
    rar
    mov d, a
    mov a, e
    rar
    mov e, a
    mov a, h
    rar
    mov h, a
    mov a, l
    rar
    mov l, a
    dcr b
    jnz .lushr_lp
    ret

; Unsigned compare __l32_a vs __l32_b: Z=1 if eq, C=1 if a < b
__l32_cmp_u:
    lda __l32_a + 3
    mov b, a
    lda __l32_b + 3
    mov c, a
    mov a, b
    cmp c
    rnz
    lda __l32_a + 2
    mov b, a
    lda __l32_b + 2
    mov c, a
    mov a, b
    cmp c
    rnz
    lda __l32_a + 1
    mov b, a
    lda __l32_b + 1
    mov c, a
    mov a, b
    cmp c
    rnz
    lda __l32_a
    mov b, a
    lda __l32_b
    mov c, a
    mov a, b
    cmp c
    ret

; Signed compare __l32_a vs __l32_b: Z=1 if eq, C=1 if a < b
__l32_cmp_s:
    lda __l32_a + 3
    xri 0x80
    mov b, a
    lda __l32_b + 3
    xri 0x80
    mov c, a
    mov a, b
    cmp c
    rnz
    lda __l32_a + 2
    mov b, a
    lda __l32_b + 2
    mov c, a
    mov a, b
    cmp c
    rnz
    lda __l32_a + 1
    mov b, a
    lda __l32_b + 1
    mov c, a
    mov a, b
    cmp c
    rnz
    lda __l32_a
    mov b, a
    lda __l32_b
    mov c, a
    mov a, b
    cmp c
    ret

section .bss
__l32_a: resb 4
__l32_b: resb 4

; === MEMBER: R80_L32M ===
extern __l32_a
extern __l32_b
global __l32_mul
section .text

; 32x32 -> 32 multiply: __l32_a * __l32_b -> DE:HL
__l32_mul:
    lxi h, 0
    shld __l32_p
    shld __l32_p + 2
    mvi b, 32
.lm_lp:
    ; Shift __l32_p left 1
    lhld __l32_p
    dad h
    shld __l32_p
    lhld __l32_p + 2
    jnc .lm_nc1
    mov a, l
    ral
    mov l, a
    mov a, h
    ral
    mov h, a
    jmp .lm_p2
.lm_nc1:
    dad h
.lm_p2:
    shld __l32_p + 2

    ; Shift __l32_a left 1, MSB -> C
    lhld __l32_a
    dad h
    shld __l32_a
    lhld __l32_a + 2
    mov a, l
    ral
    mov l, a
    mov a, h
    ral
    mov h, a
    shld __l32_a + 2
    jnc .lm_noadd

    ; __l32_p += __l32_b
    lhld __l32_p
    xchg
    lhld __l32_b
    dad d
    shld __l32_p
    lhld __l32_p + 2
    xchg
    lhld __l32_b + 2
    jnc .lm_nc2
    inx h
.lm_nc2:
    dad d
    shld __l32_p + 2
.lm_noadd:
    dcr b
    jnz .lm_lp
    lhld __l32_p + 2
    xchg
    lhld __l32_p
    ret

section .bss
__l32_p: resb 4

; === MEMBER: R80_L32D ===
extern __l32_a
extern __l32_b
extern __l32_neg
global __l32_udiv
global __l32_umod
global __l32_div
global __l32_mod
section .text

; Unsigned 32/32: __l32_a / __l32_b -> quotient in __l32_a, remainder in __l32_r
__l32_udiv_core:
    lxi h, 0
    shld __l32_r
    shld __l32_r + 2
    lda __l32_b
    mov b, a
    lda __l32_b + 1
    ora b
    mov b, a
    lda __l32_b + 2
    ora b
    mov b, a
    lda __l32_b + 3
    ora b
    jnz .ld_ok
    shld __l32_a
    shld __l32_a + 2
    ret
.ld_ok:
    mvi c, 32
.ld_lp:
    ; Shift __l32_a left 1, MSB -> C
    lhld __l32_a
    dad h
    shld __l32_a
    lhld __l32_a + 2
    mov a, l
    ral
    mov l, a
    mov a, h
    ral
    mov h, a
    shld __l32_a + 2

    ; Shift C into __l32_r left 1
    lhld __l32_r
    mov a, l
    ral
    mov l, a
    mov a, h
    ral
    mov h, a
    shld __l32_r
    lhld __l32_r + 2
    mov a, l
    ral
    mov l, a
    mov a, h
    ral
    mov h, a
    shld __l32_r + 2

    ; Trial subtract __l32_r - __l32_b -> __l32_t
    lxi h, __l32_r
    lxi d, __l32_b
    ldax d
    mov b, a
    mov a, m
    sub b
    sta __l32_t
    inx h
    inx d
    ldax d
    mov b, a
    mov a, m
    sbb b
    sta __l32_t + 1
    inx h
    inx d
    ldax d
    mov b, a
    mov a, m
    sbb b
    sta __l32_t + 2
    inx h
    inx d
    ldax d
    mov b, a
    mov a, m
    sbb b
    sta __l32_t + 3
    jc .ld_nobit

    ; __l32_r = __l32_t, set quotient bit 0
    lhld __l32_t
    shld __l32_r
    lhld __l32_t + 2
    shld __l32_r + 2
    lda __l32_a
    ori 1
    sta __l32_a
.ld_nobit:
    dcr c
    jnz .ld_lp
    ret

__l32_udiv:
    call __l32_udiv_core
    lhld __l32_a + 2
    xchg
    lhld __l32_a
    ret

__l32_umod:
    call __l32_udiv_core
    lhld __l32_r + 2
    xchg
    lhld __l32_r
    ret

__l32_div:
    lda __l32_a + 3
    mov b, a
    lda __l32_b + 3
    xra b
    push psw
    lda __l32_a + 3
    ora a
    jp .lsd_p1
    lhld __l32_a + 2
    xchg
    lhld __l32_a
    call __l32_neg
    shld __l32_a
    xchg
    shld __l32_a + 2
.lsd_p1:
    lda __l32_b + 3
    ora a
    jp .lsd_p2
    lhld __l32_b + 2
    xchg
    lhld __l32_b
    call __l32_neg
    shld __l32_b
    xchg
    shld __l32_b + 2
.lsd_p2:
    call __l32_udiv_core
    lhld __l32_a + 2
    xchg
    lhld __l32_a
    pop psw
    ora a
    rp
    jmp __l32_neg

__l32_mod:
    lda __l32_a + 3
    push psw
    ora a
    jp .lsm_p1
    lhld __l32_a + 2
    xchg
    lhld __l32_a
    call __l32_neg
    shld __l32_a
    xchg
    shld __l32_a + 2
.lsm_p1:
    lda __l32_b + 3
    ora a
    jp .lsm_p2
    lhld __l32_b + 2
    xchg
    lhld __l32_b
    call __l32_neg
    shld __l32_b
    xchg
    shld __l32_b + 2
.lsm_p2:
    call __l32_udiv_core
    lhld __l32_r + 2
    xchg
    lhld __l32_r
    pop psw
    ora a
    rp
    jmp __l32_neg

section .bss
__l32_r: resb 4
__l32_t: resb 4

; === MEMBER: R80_COPY ===
global __copy_mem
section .text

; Copy BC bytes from HL (src) to DE (dst)
__copy_mem:
    mov a, b
    ora c
    rz
    mov a, m
    stax d
    inx h
    inx d
    dcx b
    jmp __copy_mem
