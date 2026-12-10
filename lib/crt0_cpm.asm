; Copyright (C) 2026 Benoit Colson
; SPDX-License-Identifier: GPL-3.0-or-later
;
; CP/M-80 C Runtime Startup (CRT0_CPM.O) for CC.EXE -m80 + ASM80.EXE + LD.EXE -T 0x0100.
; Sets SP from CP/M BDOS top-of-TPA (0x0006), zeroes .bss, tokenizes 0x0080 command
; tail into argc/argv, calls _main(argc, argv), and warm-boots via JMP 0x0000.

extern _main
extern __bss_start
extern __bss_end
global _start
global __fp
global __ret80
global __call_hl
global __lfp16
global __lfpu8
global __lfp8
global __lfp32
global __sfp16
global __sfp8
global _cpm_bdos

section .text
_start:
    lhld 0x0006         ; CP/M BDOS entry address = top of TPA
    sphl

    ; Zero .bss (__bss_start .. __bss_end)
    lxi h, __bss_start
    lxi d, __bss_end
.bss_lp:
    mov a, l
    cmp e
    jnz .bss_wr
    mov a, h
    cmp d
    jz .bss_done
.bss_wr:
    mvi m, 0
    inx h
    jmp .bss_lp
.bss_done:

    ; Copy CP/M command tail from 0x0080 (len at 0x0080, chars at 0x0081..) to _crt_argbuf
    lda 0x0080
    mov c, a
    lxi h, 0x0081
    lxi d, _crt_argbuf
.cp_lp:
    mov a, c
    ora a
    jz .cp_done
    mov a, m
    stax d
    inx h
    inx d
    dcr c
    jmp .cp_lp
.cp_done:
    xra a
    stax d

    ; Tokenize _crt_argbuf into _crt_argv[0..15]
    lxi h, _crt_arg0
    shld _crt_argv      ; argv[0] = ""
    lxi h, _crt_argv + 2
    shld __fp           ; temp ptr into argv table
    mvi b, 1            ; B = argc
    lxi h, _crt_argbuf
.arg_skip:
    mov a, m
    ora a
    jz .arg_done
    cpi 32
    jz .arg_ws
    cpi 9
    jz .arg_ws
    mov a, b
    cpi 15
    jnc .arg_done
    ; Store HL into *(__fp), advance __fp += 2
    xchg                ; DE = token start
    lhld __fp
    mov m, e
    inx h
    mov m, d
    inx h
    shld __fp
    xchg                ; HL = token start
    inr b
.arg_tok:
    mov a, m
    ora a
    jz .arg_done
    cpi 32
    jz .arg_endtok
    cpi 9
    jz .arg_endtok
    inx h
    jmp .arg_tok
.arg_endtok:
    mvi m, 0
    inx h
    jmp .arg_skip
.arg_ws:
    inx h
    jmp .arg_skip
.arg_done:
    lhld __fp
    mvi m, 0
    inx h
    mvi m, 0            ; argv[argc] = NULL

    lxi h, 0
    shld __fp           ; clear frame pointer before _main

    lxi h, _crt_argv
    push h              ; arg1 = argv
    mov l, b
    mvi h, 0
    push h              ; arg0 = argc
    call _main
    pop b
    pop b
    jmp 0x0000          ; CP/M warm boot

; Shared function epilogue helper: preserves HL (and DE for 32-bit return)
__ret80:
    mov b, h
    mov c, l
    lhld __fp
    sphl
    pop h
    shld __fp
    mov h, b
    mov l, c
    ret

; Indirect call helper: CALL __call_hl jumps to HL
__call_hl:
    pchl

; Compact frame-pointer load/store helpers (DE = signed offset from __fp)
__lfp16:
    lhld __fp
    dad d
    mov e, m
    inx h
    mov d, m
    xchg
    ret

__lfpu8:
    lhld __fp
    dad d
    mov l, m
    mvi h, 0
    ret

__lfp8:
    lhld __fp
    dad d
    mov l, m
    mov a, l
    rlc
    sbb a
    mov h, a
    ret

__lfp32:
    lhld __fp
    dad d
    mov c, m
    inx h
    mov b, m
    inx h
    mov e, m
    inx h
    mov d, m
    mov h, b
    mov l, c
    ret

__sfp16:
    lhld __fp
    dad d
    mov m, c
    inx h
    mov m, b
    ret

__sfp8:
    lhld __fp
    dad d
    mov m, c
    ret

; uint16_t cpm_bdos(int fn, uint16_t de) -> returns A in HL
_cpm_bdos:
    lxi h, 2
    dad sp
    mov c, m
    inx h
    inx h
    mov e, m
    inx h
    mov d, m
    call 0x0005
    mov l, a
    mvi h, 0
    ret

section .bss
__fp:        resb 2
_crt_arg0:   resb 2
_crt_argv:   resb 32
_crt_argbuf: resb 130
