; Copyright (C) 2026 Benoit Colson
; SPDX-License-Identifier: GPL-3.0-or-later
;
; Native hobbyOS System Call & Utility Library (LIBOS.O) for CC.EXE (16-bit cdecl).
; Calling convention: args at [bp+4], [bp+6], [bp+8]...; return in AX; preserve BP/SI/DI.

[BITS 16]
CPU 8086

global _os_exit
global _os_putc
global _os_puts
global _os_getc
global _os_kbhit
global _os_cls
global _os_set_cursor
global _os_get_args
global _os_cpu_type
global _os_video_type
global _os_exec
global _os_mem_alloc
global _os_mem_free
global _os_mem_avail
global _os_file_delete
global _os_mkdir
global _os_rmdir
global _os_chdir
global _os_getcwd
global _os_gfx_set_mode
global _os_gfx_clear
global _os_gfx_putpixel
global _os_gfx_vsync
global _os_sound_tone
global _os_sound_stop
global _os_print_uint
global _os_print_int
global _strlen
global _strcmp
global _strcpy
global _memset
global _memcpy

section .text

; void os_exit(int code)
_os_exit:
    push bp
    mov bp, sp
    mov al, [bp + 4]
    mov ah, 0x00
    int 0x21
    pop bp
    ret

; void os_putc(char c)
_os_putc:
    push bp
    mov bp, sp
    mov al, [bp + 4]
    mov ah, 0x01
    int 0x21
    pop bp
    ret

; void os_puts(const char *s)
_os_puts:
    push bp
    mov bp, sp
    mov bx, [bp + 4]
    mov ah, 0x02
    int 0x21
    pop bp
    ret

; int os_getc(void)
_os_getc:
    mov ah, 0x03
    int 0x21
    xor ah, ah
    ret

; int os_kbhit(void)
_os_kbhit:
    mov ah, 0x04
    int 0x21
    xor ah, ah
    ret

; void os_cls(void)
_os_cls:
    mov ah, 0x05
    int 0x21
    ret

; void os_set_cursor(int row, int col)
_os_set_cursor:
    push bp
    mov bp, sp
    mov dh, [bp + 4]
    mov dl, [bp + 6]
    mov ah, 0x06
    int 0x21
    pop bp
    ret

; char *os_get_args(void)
_os_get_args:
    mov ah, 0x08
    int 0x21
    ret

; int os_cpu_type(void)
_os_cpu_type:
    mov ah, 0x0B
    int 0x21
    xor ah, ah
    ret

; int os_video_type(void)
_os_video_type:
    mov ah, 0x0C
    int 0x21
    xor ah, ah
    ret

; int os_exec(const char *filename, const char *args)
_os_exec:
    push bp
    mov bp, sp
    push di
    mov bx, [bp + 4]
    mov di, [bp + 6]
    push ds
    pop es
    mov ah, 0x20
    int 0x21
    pop di
    pop bp
    ret

; unsigned int os_mem_alloc(unsigned int paras)
_os_mem_alloc:
    push bp
    mov bp, sp
    mov bx, [bp + 4]
    mov ah, 0x30
    int 0x21
    pop bp
    ret

; void os_mem_free(unsigned int seg)
_os_mem_free:
    push bp
    mov bp, sp
    mov bx, [bp + 4]
    mov ah, 0x31
    int 0x21
    pop bp
    ret

; unsigned int os_mem_avail(void)
_os_mem_avail:
    mov ah, 0x32
    int 0x21
    ret

; int os_file_delete(const char *path)
_os_file_delete:
    push bp
    mov bp, sp
    mov bx, [bp + 4]
    mov ah, 0x13
    int 0x21
    pop bp
    ret

; int os_mkdir(const char *path)
_os_mkdir:
    push bp
    mov bp, sp
    mov bx, [bp + 4]
    mov ah, 0x15
    int 0x21
    pop bp
    ret

; int os_rmdir(const char *path)
_os_rmdir:
    push bp
    mov bp, sp
    mov bx, [bp + 4]
    mov ah, 0x16
    int 0x21
    pop bp
    ret

; int os_chdir(const char *path)
_os_chdir:
    push bp
    mov bp, sp
    mov bx, [bp + 4]
    mov ah, 0x17
    int 0x21
    pop bp
    ret

; int os_getcwd(char *buf, unsigned int max_len)
_os_getcwd:
    push bp
    mov bp, sp
    push di
    mov di, [bp + 4]
    mov cx, [bp + 6]
    push ds
    pop es
    mov ah, 0x18
    int 0x21
    pop di
    pop bp
    ret

; int os_gfx_set_mode(int mode)
_os_gfx_set_mode:
    push bp
    mov bp, sp
    mov al, [bp + 4]
    mov ah, 0x60
    int 0x21
    pop bp
    ret

; void os_gfx_clear(int color)
_os_gfx_clear:
    push bp
    mov bp, sp
    mov al, [bp + 4]
    mov ah, 0x64
    int 0x21
    pop bp
    ret

; void os_gfx_putpixel(int x, int y, int color)
_os_gfx_putpixel:
    push bp
    mov bp, sp
    mov cx, [bp + 4]
    mov dx, [bp + 6]
    mov al, [bp + 8]
    mov ah, 0x65
    int 0x21
    pop bp
    ret

; void os_gfx_vsync(void)
_os_gfx_vsync:
    mov ah, 0x63
    int 0x21
    ret

; void os_sound_tone(unsigned int freq_hz)
_os_sound_tone:
    push bp
    mov bp, sp
    mov bx, [bp + 4]
    mov ah, 0x71
    int 0x21
    pop bp
    ret

; void os_sound_stop(void)
_os_sound_stop:
    mov ah, 0x72
    int 0x21
    ret

; void os_print_uint(unsigned int v)
_os_print_uint:
    push bp
    mov bp, sp
    mov ax, [bp + 4]
    xor cx, cx
    mov bx, 10
.pu_div:
    xor dx, dx
    div bx
    push dx
    inc cx
    test ax, ax
    jnz .pu_div
.pu_out:
    pop ax
    add al, '0'
    mov ah, 0x01
    int 0x21
    loop .pu_out
    pop bp
    ret

; void os_print_int(int v)
_os_print_int:
    push bp
    mov bp, sp
    mov ax, [bp + 4]
    test ax, ax
    jns .pi_pos
    push ax
    mov al, '-'
    mov ah, 0x01
    int 0x21
    pop ax
    neg ax
.pi_pos:
    push ax
    call _os_print_uint
    add sp, 2
    pop bp
    ret

; unsigned int strlen(const char *s)
_strlen:
    push bp
    mov bp, sp
    push si
    mov si, [bp + 4]
    xor ax, ax
.sl_loop:
    cmp byte [si], 0
    je .sl_done
    inc si
    inc ax
    jmp .sl_loop
.sl_done:
    pop si
    pop bp
    ret

; int strcmp(const char *a, const char *b)
_strcmp:
    push bp
    mov bp, sp
    push si
    push di
    mov si, [bp + 4]
    mov di, [bp + 6]
.sc_loop:
    mov al, [si]
    mov dl, [di]
    cmp al, dl
    jne .sc_diff
    test al, al
    jz .sc_eq
    inc si
    inc di
    jmp .sc_loop
.sc_eq:
    xor ax, ax
    jmp .sc_done
.sc_diff:
    xor ah, ah
    xor dh, dh
    sub ax, dx
.sc_done:
    pop di
    pop si
    pop bp
    ret

; char *strcpy(char *dst, const char *src)
_strcpy:
    push bp
    mov bp, sp
    push si
    push di
    mov di, [bp + 4]
    mov si, [bp + 6]
    mov ax, di
.scp_loop:
    mov dl, [si]
    mov [di], dl
    inc si
    inc di
    test dl, dl
    jnz .scp_loop
    pop di
    pop si
    pop bp
    ret

; void *memset(void *dst, int val, unsigned int n)
_memset:
    push bp
    mov bp, sp
    push di
    mov di, [bp + 4]
    mov al, [bp + 6]
    mov cx, [bp + 8]
    mov dx, di
    push ds
    pop es
    rep stosb
    mov ax, dx
    pop di
    pop bp
    ret

; void *memcpy(void *dst, const void *src, unsigned int n)
_memcpy:
    push bp
    mov bp, sp
    push si
    push di
    mov di, [bp + 4]
    mov si, [bp + 6]
    mov cx, [bp + 8]
    mov dx, di
    push ds
    pop es
    rep movsb
    mov ax, dx
    pop di
    pop si
    pop bp
    ret
