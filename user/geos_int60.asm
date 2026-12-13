; Copyright (C) 2026 Benoit Colson
; SPDX-License-Identifier: GPL-3.0-or-later
;
; hobbyOS GEOS Resident INT 0x60 Vector Hook & Stack-Switching API Thunks
; (Strict 8086, Medium Model)
;
; Every exported GEOS API function switches DS = ES = SS = GEOS_DS onto a
; dedicated 4 KB stack in GEOS.EXE's DGROUP, copies cdecl arguments from
; the caller's stack, invokes the C implementation with SS == DS, and
; restores the caller's SS:SP/DS/ES cleanly while preserving DX:AX.

CPU 8086
BITS 16

segment _TEXT class=CODE

global _geos_int60_install
global _geos_int60_uninstall
global _geos_task_resume
global _geos_task_yield

s_geos_ds:   dw 0
s_api_off:   dw 0
s_api_sp:    dw 0
s_old_off:   dw 0
s_old_seg:   dw 0
s_installed: db 0
s_kernal_ss: dw 0
s_kernal_sp: dw 0
s_caller_ss: dw 0
s_caller_sp: dw 0

; INT 0x60 ISR:
; In:  AX = 0x4745 ('GE')
; Out: AX = 0x4F53 ('OS'), ES:BX = far ptr to geos_api_t
geos_int60_isr:
    cmp ax, 0x4745
    jne .done
    mov ax, 0x4F53
    mov es, [cs:s_geos_ds]
    mov bx, [cs:s_api_off]
.done:
    iret

; Medium model (__far __cdecl): [bp+6]=geos_ds, [bp+8]=api_off, [bp+10]=api_sp
_geos_int60_install:
    push bp
    mov bp, sp
    push es
    push ax

    mov ax, [bp+6]
    mov [cs:s_geos_ds], ax
    mov ax, [bp+8]
    mov [cs:s_api_off], ax
    mov ax, [bp+10]
    mov [cs:s_api_sp], ax

    cmp byte [cs:s_installed], 1
    je .already

    cli
    xor ax, ax
    mov es, ax
    mov ax, [es:0x0180]
    mov [cs:s_old_off], ax
    mov ax, [es:0x0182]
    mov [cs:s_old_seg], ax

    mov word [es:0x0180], geos_int60_isr
    mov [es:0x0182], cs
    mov byte [cs:s_installed], 1
    sti

.already:
    pop ax
    pop es
    pop bp
    retf

_geos_int60_uninstall:
    push bp
    mov bp, sp
    push es
    push ax

    cmp byte [cs:s_installed], 0
    je .not_inst

    cli
    xor ax, ax
    mov es, ax
    mov ax, [cs:s_old_off]
    mov [es:0x0180], ax
    mov ax, [cs:s_old_seg]
    mov [es:0x0182], ax
    mov byte [cs:s_installed], 0
    sti

.not_inst:
    pop ax
    pop es
    pop bp
    retf

; =========================================================================
; Common Stack-Switching Thunk
; In:  SI = target offset, DI = target seg, CX = arg word count
;      Caller stack: [SP+0]=ES, [SP+2]=DS, [SP+4]=DI, [SP+6]=SI,
;                    [SP+8]=BP, [SP+10]=ret_ip, [SP+12]=ret_cs, [SP+14]=arg0
; =========================================================================
_geos_thunk_common:
    mov dx, ss
    mov ax, sp
    mov [cs:s_caller_ss], dx
    mov [cs:s_caller_sp], ax
    mov bx, [cs:s_geos_ds]

    cli
    mov ss, bx
    mov sp, [cs:s_api_sp]
    sti

    push dx                 ; [bp+6] = caller_SS
    push ax                 ; [bp+4] = caller_SP
    push di                 ; [bp+2] = target_CS
    push si                 ; [bp+0] = target_IP
    mov bp, sp

    test cx, cx
    jz .no_args
    mov es, bx              ; ES = GEOS_DS
    mov ds, dx              ; DS = caller_SS
    mov si, ax
    add si, 14              ; DS:SI = &arg0 on caller stack
    mov ax, cx
    shl ax, 1               ; byte count
    sub sp, ax
    mov di, sp              ; ES:DI = dst on GEOS stack
    cld
    rep movsw
.no_args:
    mov ds, bx              ; DS = ES = SS = GEOS_DS
    mov es, bx
    call far [bp]           ; invoke C target, returns DX:AX

    mov sp, bp
    add sp, 4               ; discard target far ptr
    pop bx                  ; caller_SP
    pop cx                  ; caller_SS

    cli
    mov ss, cx
    mov sp, bx
    sti

    pop es
    pop ds
    pop di
    pop si
    pop bp
    retf

; Helper macro: declare extern C implementation & global thunk stub
%macro API_THUNK 2
extern _api_%1
global _thunk_%1
_thunk_%1:
    push bp
    push si
    push di
    push ds
    push es
    mov si, _api_%1
    mov di, seg _api_%1
    mov cx, %2
    jmp _geos_thunk_common
%endmacro

; Arg word counts (16-bit int/uint8=1 word, __far ptr=2 words)
API_THUNK fb_ptr,           0
API_THUNK dirty_add,        4
API_THUNK dirty_all,        0
API_THUNK flush,            0
API_THUNK bg_capture_all,   0
API_THUNK bg_save_rect,     4
API_THUNK recover_rect,     4

API_THUNK putpixel,         3
API_THUNK getpixel,         2
API_THUNK hline,            4
API_THUNK vline,            4
API_THUNK line,             5
API_THUNK rect_fill,        5
API_THUNK rect_frame,       5
API_THUNK rect_invert,      4
API_THUNK rect_shadow,      5
API_THUNK blit_bitmap,      7

API_THUNK char_width,       1
API_THUNK text_width,       2
API_THUNK draw_text,        5
API_THUNK draw_text_clip,   6

API_THUNK cursor_show,      0
API_THUNK cursor_hide,      0
API_THUNK cursor_move,      2
API_THUNK cursor_set_icon,  2
API_THUNK input_poll,       12
API_THUNK get_ticks,        0

API_THUNK get_icon,         1
API_THUNK icon_for_file,    3
API_THUNK draw_icon,        7
API_THUNK draw_button,      7
API_THUNK menu_layout,      3
API_THUNK menu_draw_bar,    4
API_THUNK menu_track,       4
API_THUNK dlg_alert,        6
API_THUNK dlg_confirm,      6
API_THUNK dlg_input,        7

API_THUNK vlir_create,      9
API_THUNK vlir_read_header, 4
API_THUNK vlir_read_record, 6
API_THUNK vlir_write_record,6
API_THUNK scrap_get_dir,    3
API_THUNK scrap_write_text, 3
API_THUNK scrap_read_text,  3
API_THUNK scrap_write_photo,5
API_THUNK scrap_read_photo, 7
API_THUNK swap_save,        2
API_THUNK swap_restore,     2

API_THUNK da_notepad,       2
API_THUNK da_calculator,    0
API_THUNK da_sysinfo,       0
API_THUNK da_view_text,     2

API_THUNK get_session,      0
API_THUNK exec_geo,         4
API_THUNK exec_cli,         4
API_THUNK request_quit,     0
API_THUNK app_exit,         1
API_THUNK open_task_switcher, 0
API_THUNK task_count,       0

; =========================================================================
; Cooperative Task Switcher: Resume & Yield
; geos_task_ctx_t layout:
;   +0: cs, +2: ip, +4: ss, +6: sp, +8: es, +10: is_resumed
; =========================================================================

; uint16_t __far __cdecl geos_task_resume(geos_task_ctx_t *ctx)
_geos_task_resume:
    push bp
    mov bp, sp
    push si
    push di
    push ds
    push es

    mov [cs:s_kernal_ss], ss
    mov [cs:s_kernal_sp], sp

    mov si, [bp+6]          ; SI = ctx (near ptr in GEOS_DS)
    mov al, [si+10]         ; is_resumed?
    mov bx, [si+4]          ; task SS
    mov cx, [si+6]          ; task SP

    test al, al
    jnz .resume_suspended

    ; Fresh task launch: push CS:IP on task stack, set ES=DS=PSP, retf
    mov dx, [si+0]          ; task CS
    mov ax, [si+2]          ; task IP
    mov di, [si+8]          ; task ES (PSP seg)
    cli
    mov ss, bx
    mov sp, cx
    sti
    push dx
    push ax
    mov es, di
    mov ds, di
    xor ax, ax
    xor bx, bx
    xor cx, cx
    xor dx, dx
    xor si, si
    xor di, di
    xor bp, bp
    retf

.resume_suspended:
    ; Suspended task inside _geos_thunk_common: restore task SS:SP & pop regs
    cli
    mov ss, bx
    mov sp, cx
    sti
    pop es
    pop ds
    pop di
    pop si
    pop bp
    xor ax, ax
    xor dx, dx
    retf

; void __far __cdecl geos_task_yield(uint16_t reason, geos_task_ctx_t *save_ctx)
_geos_task_yield:
    push bp
    mov bp, sp
    mov ax, [bp+6]          ; AX = reason
    mov si, [bp+8]          ; SI = save_ctx (near ptr in GEOS_DS, or 0)
    test si, si
    jz .no_save
    mov bx, [cs:s_caller_ss]
    mov [si+4], bx          ; save_ctx->ss
    mov bx, [cs:s_caller_sp]
    mov [si+6], bx          ; save_ctx->sp
    mov byte [si+10], 1     ; save_ctx->is_resumed = 1
.no_save:
    cli
    mov ss, [cs:s_kernal_ss]
    mov sp, [cs:s_kernal_sp]
    sti
    pop es
    pop ds
    pop di
    pop si
    pop bp
    retf
