; Copyright (C) 2026 Benoit Colson
; SPDX-License-Identifier: GPL-3.0-or-later
;
; Real-mode 8086 Debugger Context Switch, Trap Handlers (INT 01/03/21) & Port I/O.

[BITS 16]
CPU 8086

extern _g_dbg_regs

global _dbg_run_target
global _dbg_inb
global _dbg_outb

section _TEXT class=CODE

s_host_ds:      dw 0
s_host_ss:      dw 0
s_host_sp:      dw 0

s_orig_int1_o:  dw 0
s_orig_int1_s:  dw 0
s_orig_int3_o:  dw 0
s_orig_int3_s:  dw 0
s_orig_int21_o: dw 0
s_orig_int21_s: dw 0

s_tmp_ax:       dw 0
s_tmp_bx:       dw 0
s_tmp_ds:       dw 0
s_tmp_reason:   dw 0

; ---------------------------------------------------------------------------
; void dbg_run_target(void)
; Hooks INT 0x01, INT 0x03, INT 0x21 (AH=00 exit intercept), switches to
; g_dbg_regs context, and returns when a trap or SYS_EXIT fires.
; ---------------------------------------------------------------------------
_dbg_run_target:
    push bp
    push si
    push di
    pushf

    cli
    mov [cs:s_host_ds], ds
    mov [cs:s_host_ss], ss
    mov [cs:s_host_sp], sp

    ; Save & hook IVT vectors 0x01, 0x03, 0x21
    xor ax, ax
    mov es, ax

    mov ax, [es:0x0004]
    mov [cs:s_orig_int1_o], ax
    mov ax, [es:0x0006]
    mov [cs:s_orig_int1_s], ax
    mov word [es:0x0004], isr_int1
    mov [es:0x0006], cs

    mov ax, [es:0x000C]
    mov [cs:s_orig_int3_o], ax
    mov ax, [es:0x000E]
    mov [cs:s_orig_int3_s], ax
    mov word [es:0x000C], isr_int3
    mov [es:0x000E], cs

    mov ax, [es:0x0084]
    mov [cs:s_orig_int21_o], ax
    mov ax, [es:0x0086]
    mov [cs:s_orig_int21_s], ax
    mov word [es:0x0084], isr_int21
    mov [es:0x0086], cs

    ; Load target context from _g_dbg_regs (DS = host DS)
    mov bx, _g_dbg_regs
    mov ax, [bx + 0]
    mov [cs:s_tmp_ax], ax
    mov ax, [bx + 2]
    mov [cs:s_tmp_bx], ax
    mov ax, [bx + 16]
    mov [cs:s_tmp_ds], ax

    mov cx, [bx + 4]
    mov dx, [bx + 6]
    mov si, [bx + 8]
    mov di, [bx + 10]
    mov bp, [bx + 12]
    mov es, [bx + 18]

    ; Switch to target stack and push IRET frame (FLAGS, CS, IP)
    mov ss, [bx + 20]
    mov sp, [bx + 14]
    push word [bx + 26]         ; FLAGS (includes TF if single-stepping)
    push word [bx + 22]         ; CS
    push word [bx + 24]         ; IP

    mov ax, [cs:s_tmp_ax]
    mov ds, [cs:s_tmp_ds]
    mov bx, [cs:s_tmp_bx]
    iret

; ---------------------------------------------------------------------------
; Trap & Exit ISRs
; ---------------------------------------------------------------------------
isr_int1:
    cli
    mov [cs:s_tmp_ax], ax
    mov word [cs:s_tmp_reason], 1
    jmp short trap_common

isr_int3:
    cli
    mov [cs:s_tmp_ax], ax
    mov word [cs:s_tmp_reason], 3
    jmp short trap_common

isr_int21:
    cmp ah, 0x00                ; SYS_EXIT?
    je .is_exit
    jmp far [cs:s_orig_int21_o] ; Chain all other hobbyOS syscalls to kernel
.is_exit:
    cli
    mov [cs:s_tmp_ax], ax
    mov word [cs:s_tmp_reason], 0x21

trap_common:
    mov [cs:s_tmp_bx], bx
    mov [cs:s_tmp_ds], ds
    mov ds, [cs:s_host_ds]

    mov bx, _g_dbg_regs
    mov ax, [cs:s_tmp_ax]
    mov [bx + 0], ax
    mov ax, [cs:s_tmp_bx]
    mov [bx + 2], ax
    mov [bx + 4], cx
    mov [bx + 6], dx
    mov [bx + 8], si
    mov [bx + 10], di
    mov [bx + 12], bp
    mov ax, [cs:s_tmp_ds]
    mov [bx + 16], ax
    mov [bx + 18], es
    mov [bx + 20], ss

    ; Pop IRET frame from target stack: IP, CS, FLAGS
    pop word [bx + 24]          ; IP
    pop word [bx + 22]          ; CS
    pop ax                      ; FLAGS
    and ax, 0xFEFF              ; Clear Trap Flag (TF)
    mov [bx + 26], ax
    mov [bx + 14], sp           ; Target SP before trap

    mov ax, [cs:s_tmp_reason]
    mov [bx + 28], ax
    mov ax, [cs:s_tmp_ax]
    and ax, 0x00FF
    mov [bx + 30], ax           ; Exit code (AL)

    ; Restore original IVT vectors
    xor ax, ax
    mov es, ax

    mov ax, [cs:s_orig_int1_o]
    mov [es:0x0004], ax
    mov ax, [cs:s_orig_int1_s]
    mov [es:0x0006], ax

    mov ax, [cs:s_orig_int3_o]
    mov [es:0x000C], ax
    mov ax, [cs:s_orig_int3_s]
    mov [es:0x000E], ax

    mov ax, [cs:s_orig_int21_o]
    mov [es:0x0084], ax
    mov ax, [cs:s_orig_int21_s]
    mov [es:0x0086], ax

    ; Restore host DEBUG stack & segments
    mov ss, [cs:s_host_ss]
    mov sp, [cs:s_host_sp]
    mov ds, [cs:s_host_ds]
    mov es, [cs:s_host_ds]

    popf
    pop di
    pop si
    pop bp
    ret

; ---------------------------------------------------------------------------
; uint8_t dbg_inb(uint16_t port)   [bp+4] = port  (cdecl)
; ---------------------------------------------------------------------------
_dbg_inb:
    push bp
    mov bp, sp
    mov dx, [bp + 4]
    in al, dx
    xor ah, ah
    pop bp
    ret

; ---------------------------------------------------------------------------
; void dbg_outb(uint16_t port, uint8_t val)  [bp+4] = port, [bp+6] = val
; ---------------------------------------------------------------------------
_dbg_outb:
    push bp
    mov bp, sp
    mov dx, [bp + 4]
    mov al, [bp + 6]
    out dx, al
    pop bp
    ret
