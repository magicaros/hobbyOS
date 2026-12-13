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

s_geos_ds:   dw 0
s_api_off:   dw 0
s_api_sp:    dw 0
s_old_off:   dw 0
s_old_seg:   dw 0
s_installed: db 0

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
