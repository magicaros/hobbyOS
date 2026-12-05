; Copyright (C) 2026 Benoit Colson
; SPDX-License-Identifier: GPL-3.0-or-later
;
; Multi-module linker library sample (assemble with: asm -f obj linklib.asm)

[BITS 16]
CPU 8086

global _puts
global _add_vals
global _far_puts

section .text
; BX = pointer to NUL-terminated string in DS
_puts:
    mov ah, 0x02        ; SYS_PUTS
    int 0x21
    ret

; AX = AX + BX
_add_vals:
    add ax, bx
    ret

; Far callable helper for MZ .EXE SEG16 relocation testing
_far_puts:
    mov ah, 0x02        ; SYS_PUTS
    int 0x21
    retf
