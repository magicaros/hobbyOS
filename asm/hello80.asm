; Copyright (C) 2026 Benoit Colson
; SPDX-License-Identifier: GPL-3.0-or-later
;
; CP/M-80 Hello World (/SRC/ASM/HELLO80.ASM) for ASM80.EXE + CPM.BIN:
;   asm80 /SRC/ASM/HELLO80.ASM -o /HELLO80.COM
;   cpm /HELLO80.COM

org 0x0100

BDOS        equ 0x0005
BDOS_PRSTR  equ 9

start:
    lxi d, msg
    mvi c, BDOS_PRSTR
    call BDOS
    jmp 0x0000

msg:
    db "Hello from Intel 8080 (ASM80.EXE + CPM.BIN)!", 13, 10, "$"
