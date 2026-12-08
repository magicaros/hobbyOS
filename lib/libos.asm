; Copyright (C) 2026 Benoit Colson
; SPDX-License-Identifier: GPL-3.0-or-later
;
; Native hobbyOS System Call & Utility Library (LIBOS.LIB) for CC.EXE (16-bit cdecl).
; Split into per-function archive members via '; === MEMBER: <name> ==='.
; Calling convention: args at [bp+4], [bp+6], [bp+8]...; return in AX; preserve BP/SI/DI.

; === MEMBER: OS_EXIT ===
global _os_exit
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

; === MEMBER: OS_PUTC ===
global _os_putc
section .text
; void os_putc(char c)
_os_putc:
    push bp
    mov bp, sp
    mov al, [bp + 4]
    mov ah, 0x01
    int 0x21
    pop bp
    ret

; === MEMBER: OS_PUTS ===
global _os_puts
section .text
; void os_puts(const char *s)
_os_puts:
    push bp
    mov bp, sp
    mov bx, [bp + 4]
    mov ah, 0x02
    int 0x21
    pop bp
    ret

; === MEMBER: OS_GETC ===
global _os_getc
section .text
; int os_getc(void)
_os_getc:
    mov ah, 0x03
    int 0x21
    xor ah, ah
    ret

; === MEMBER: OS_KBHIT ===
global _os_kbhit
section .text
; int os_kbhit(void)
_os_kbhit:
    mov ah, 0x04
    int 0x21
    xor ah, ah
    ret

; === MEMBER: OS_KGETC ===
global _os_keyb_getc_direct
section .text
; uint16_t os_keyb_getc_direct(void)
_os_keyb_getc_direct:
    mov ah, 0x0E
    mov al, 3
    int 0x21
    ret

; === MEMBER: OS_KKBHIT ===
global _os_keyb_kbhit_direct
section .text
; int os_keyb_kbhit_direct(void)
_os_keyb_kbhit_direct:
    mov ah, 0x0E
    mov al, 4
    int 0x21
    ret

; === MEMBER: OS_KSETMAP ===
global _os_keyb_set_map
section .text
; int os_keyb_set_map(const os_keymap_t __far *map)
_os_keyb_set_map:
    push bp
    mov bp, sp
    push di
    mov di, [bp + 4]
    mov es, [bp + 6]
    mov ah, 0x50
    int 0x21
    pop di
    pop bp
    ret

; === MEMBER: OS_KNAME ===
global _os_keyb_get_name
section .text
; int os_keyb_get_name(char __far *name_buf)
_os_keyb_get_name:
    push bp
    mov bp, sp
    push di
    mov di, [bp + 4]
    mov es, [bp + 6]
    mov ah, 0x51
    int 0x21
    pop di
    pop bp
    ret

; === MEMBER: OS_KSTATE ===
global _os_keyb_state
section .text
; int os_keyb_state(uint8_t scancode)
_os_keyb_state:
    push bp
    mov bp, sp
    mov bl, [bp + 4]
    mov ah, 0x52
    int 0x21
    pop bp
    ret

; === MEMBER: OS_CLS ===
global _os_cls
section .text
; void os_cls(void)
_os_cls:
    mov ah, 0x05
    int 0x21
    ret

; === MEMBER: OS_CURSOR ===
global _os_set_cursor
section .text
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

; === MEMBER: OS_ARGS ===
global _os_get_args
section .text
; char *os_get_args(void)
_os_get_args:
    mov ah, 0x08
    int 0x21
    ret

; === MEMBER: OS_CPU ===
global _os_cpu_type
section .text
; int os_cpu_type(void)
_os_cpu_type:
    mov ah, 0x0B
    int 0x21
    xor ah, ah
    ret

; === MEMBER: OS_VIDEO ===
global _os_video_type
section .text
; int os_video_type(void)
_os_video_type:
    mov ah, 0x0C
    int 0x21
    xor ah, ah
    ret

; === MEMBER: OS_EXEC ===
global _os_exec
section .text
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

; === MEMBER: GET_DS ===
global _get_ds
section .text
; uint16_t get_ds(void)
_get_ds:
    mov ax, ds
    ret

; === MEMBER: OS_MALLOC ===
global _os_mem_alloc
section .text
; unsigned int os_mem_alloc(unsigned int paras)
_os_mem_alloc:
    push bp
    mov bp, sp
    mov bx, [bp + 4]
    mov ah, 0x30
    int 0x21
    pop bp
    ret

; === MEMBER: OS_MFREE ===
global _os_mem_free
section .text
; void os_mem_free(unsigned int seg)
_os_mem_free:
    push bp
    mov bp, sp
    mov bx, [bp + 4]
    mov ah, 0x31
    int 0x21
    pop bp
    ret

; === MEMBER: OS_MAVAIL ===
global _os_mem_avail
section .text
; unsigned int os_mem_avail(void)
_os_mem_avail:
    mov ah, 0x32
    int 0x21
    ret

; === MEMBER: OS_FDEL ===
global _os_file_delete
section .text
; int os_file_delete(const char *path)
_os_file_delete:
    push bp
    mov bp, sp
    mov bx, [bp + 4]
    mov ah, 0x13
    int 0x21
    pop bp
    ret

; === MEMBER: OS_FSIZE ===
global _os_file_size
section .text
; long os_file_size(const char *path) -> DX:AX
_os_file_size:
    push bp
    mov bp, sp
    mov bx, [bp + 4]
    mov ah, 0x12
    int 0x21
    pop bp
    ret

; === MEMBER: OS_FREAD ===
global _os_file_read
section .text
; uint16_t os_file_read(const char *path, void __far *buf, uint16_t max_len)
_os_file_read:
    push bp
    mov bp, sp
    push di
    mov bx, [bp + 4]
    mov di, [bp + 6]
    mov es, [bp + 8]
    mov cx, [bp + 10]
    mov ah, 0x10
    int 0x21
    pop di
    pop bp
    ret

; === MEMBER: OS_FWRITE ===
global _os_file_write
section .text
; uint16_t os_file_write(const char *path, const void __far *buf, uint16_t len)
_os_file_write:
    push bp
    mov bp, sp
    push di
    mov bx, [bp + 4]
    mov di, [bp + 6]
    mov es, [bp + 8]
    mov cx, [bp + 10]
    mov ah, 0x11
    int 0x21
    pop di
    pop bp
    ret

; === MEMBER: OS_FRDOFF ===
global _os_file_read_offset
section .text
; uint16_t os_file_read_offset(const char *path, void __far *buf, uint16_t max_len, uint32_t offset)
; [bp+4]=path, [bp+6]=buf_off, [bp+8]=buf_seg, [bp+10]=max_len, [bp+12]=off_lo, [bp+14]=off_hi
_os_file_read_offset:
    push bp
    mov bp, sp
    push si
    push di
    mov bx, [bp + 4]
    mov di, [bp + 6]
    mov es, [bp + 8]
    mov cx, [bp + 10]
    mov si, [bp + 12]
    mov dx, [bp + 14]
    mov ah, 0x2B
    int 0x21
    pop di
    pop si
    pop bp
    ret

; === MEMBER: OS_FWROFF ===
global _os_file_write_offset
section .text
; uint16_t os_file_write_offset(const char *path, const void __far *buf, uint16_t len, uint32_t offset)
_os_file_write_offset:
    push bp
    mov bp, sp
    push si
    push di
    mov bx, [bp + 4]
    mov di, [bp + 6]
    mov es, [bp + 8]
    mov cx, [bp + 10]
    mov si, [bp + 12]
    mov dx, [bp + 14]
    mov ah, 0x2C
    int 0x21
    pop di
    pop si
    pop bp
    ret

; === MEMBER: OS_DIR ===
global _os_dir_entry
section .text
; int os_dir_entry(uint16_t index, os_dir_entry_t __far *entry)
_os_dir_entry:
    push bp
    mov bp, sp
    push di
    xor bx, bx
    mov cx, [bp + 4]
    mov di, [bp + 6]
    mov es, [bp + 8]
    mov ah, 0x14
    int 0x21
    pop di
    pop bp
    ret

; === MEMBER: OS_DIRAT ===
global _os_dir_entry_at
section .text
; int os_dir_entry_at(const char *path, uint16_t index, os_dir_entry_t __far *entry)
_os_dir_entry_at:
    push bp
    mov bp, sp
    push di
    mov bx, [bp + 4]
    mov cx, [bp + 6]
    mov di, [bp + 8]
    mov es, [bp + 10]
    mov ah, 0x14
    int 0x21
    pop di
    pop bp
    ret

; === MEMBER: OS_MKDIR ===
global _os_mkdir
section .text
; int os_mkdir(const char *path)
_os_mkdir:
    push bp
    mov bp, sp
    mov bx, [bp + 4]
    mov ah, 0x15
    int 0x21
    pop bp
    ret

; === MEMBER: OS_RMDIR ===
global _os_rmdir
section .text
; int os_rmdir(const char *path)
_os_rmdir:
    push bp
    mov bp, sp
    mov bx, [bp + 4]
    mov ah, 0x16
    int 0x21
    pop bp
    ret

; === MEMBER: OS_CHDIR ===
global _os_chdir
section .text
; int os_chdir(const char *path)
_os_chdir:
    push bp
    mov bp, sp
    mov bx, [bp + 4]
    mov ah, 0x17
    int 0x21
    pop bp
    ret

; === MEMBER: OS_GETCWD ===
global _os_getcwd
section .text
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

; === MEMBER: OS_GMODE ===
global _os_gfx_set_mode
section .text
; int os_gfx_set_mode(int mode)
_os_gfx_set_mode:
    push bp
    mov bp, sp
    mov al, [bp + 4]
    mov ah, 0x60
    int 0x21
    pop bp
    ret

; === MEMBER: OS_GCLEAR ===
global _os_gfx_clear
section .text
; void os_gfx_clear(int color)
_os_gfx_clear:
    push bp
    mov bp, sp
    mov al, [bp + 4]
    mov ah, 0x64
    int 0x21
    pop bp
    ret

; === MEMBER: OS_GPIX ===
global _os_gfx_putpixel
section .text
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

; === MEMBER: OS_GVSYNC ===
global _os_gfx_vsync
section .text
; void os_gfx_vsync(void)
_os_gfx_vsync:
    mov ah, 0x63
    int 0x21
    ret

; === MEMBER: OS_STONE ===
global _os_sound_tone
section .text
; void os_sound_tone(unsigned int freq_hz)
_os_sound_tone:
    push bp
    mov bp, sp
    mov bx, [bp + 4]
    mov ah, 0x71
    int 0x21
    pop bp
    ret

; === MEMBER: OS_SSTOP ===
global _os_sound_stop
section .text
; void os_sound_stop(void)
_os_sound_stop:
    mov ah, 0x72
    int 0x21
    ret

; === MEMBER: OS_SGVOL ===
global _os_sound_get_vol
section .text
; int16_t os_sound_get_vol(uint8_t channel)
_os_sound_get_vol:
    push bp
    mov bp, sp
    mov bl, [bp + 4]
    xor bh, bh
    mov ah, 0x74
    int 0x21
    pop bp
    ret

; === MEMBER: OS_SSVOL ===
global _os_sound_set_vol
section .text
; int16_t os_sound_set_vol(uint8_t channel, uint8_t pct)
_os_sound_set_vol:
    push bp
    mov bp, sp
    mov bl, [bp + 4]
    xor bh, bh
    mov cl, [bp + 6]
    xor ch, ch
    mov ah, 0x75
    int 0x21
    pop bp
    ret

; === MEMBER: OS_SINFO ===
global _os_sound_info_ex
section .text
; int os_sound_info_ex(uint16_t *port, uint16_t *channels, uint8_t *sb_type, uint16_t *sb_base)
; [bp+4]=port, [bp+6]=channels, [bp+8]=sb_type, [bp+10]=sb_base
_os_sound_info_ex:
    push bp
    mov bp, sp
    push si
    mov ah, 0x70
    int 0x21            ; AX=dev, BX=port, CX=channels, DX=(sb_type<<8)|sb_base_lo
    push ax             ; save return value (dev)
    mov si, [bp + 4]
    test si, si
    jz .no_port
    mov [si], bx
.no_port:
    mov si, [bp + 6]
    test si, si
    jz .no_ch
    mov [si], cx
.no_ch:
    mov si, [bp + 8]
    test si, si
    jz .no_sbt
    mov [si], dh
.no_sbt:
    mov si, [bp + 10]
    test si, si
    jz .no_sbb
    xor ah, ah
    mov al, dl
    test al, al
    jz .sbb_zero
    or ax, 0x0200
.sbb_zero:
    mov [si], ax
.no_sbb:
    pop ax
    pop si
    pop bp
    ret

; === MEMBER: OS_SBNAME ===
global _os_sound_sb_name
section .text
; const char *os_sound_sb_name(uint8_t sb_type)
_os_sound_sb_name:
    push bp
    mov bp, sp
    mov al, [bp + 4]
    cmp al, 4
    je .sb16
    cmp al, 3
    je .sbpro
    cmp al, 2
    je .sb20
    cmp al, 1
    je .sb10
    mov ax, .s_none
    pop bp
    ret
.sb16:
    mov ax, .s_16
    pop bp
    ret
.sbpro:
    mov ax, .s_pro
    pop bp
    ret
.sb20:
    mov ax, .s_20
    pop bp
    ret
.sb10:
    mov ax, .s_10
    pop bp
    ret
section .data
.s_16:   db "Sound Blaster 16 (CT1745 Mixer)", 0
.s_pro:  db "Sound Blaster Pro (CT1345 Mixer)", 0
.s_20:   db "Sound Blaster 2.0", 0
.s_10:   db "Sound Blaster 1.0/1.5", 0
.s_none: db "None / Unsupported", 0

; === MEMBER: OS_PUINT ===
global _os_print_uint
section .text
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

; === MEMBER: OS_PINT ===
extern _os_print_uint
global _os_print_int
section .text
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

; === MEMBER: OS_PULONG ===
global _os_print_ulong
section .text
; void os_print_ulong(unsigned long v)  [bp+4]=lo, [bp+6]=hi
_os_print_ulong:
    push bp
    mov bp, sp
    push si
    push di
    mov ax, [bp + 4]    ; lo
    mov dx, [bp + 6]    ; hi
    xor cx, cx          ; digit count
    mov bx, 10
.pul_div:
    mov si, ax          ; save lo
    mov ax, dx          ; ax = hi
    xor dx, dx
    div bx              ; ax = hi/10, dx = hi%10
    mov di, ax          ; di = new_hi
    mov ax, si          ; dx:ax = (hi%10):lo
    div bx              ; ax = new_lo, dx = digit (0..9)
    push dx
    inc cx
    mov dx, di          ; dx = new_hi
    mov si, ax
    or  si, dx
    jnz .pul_div
.pul_out:
    pop ax
    add al, '0'
    mov ah, 0x01
    int 0x21
    loop .pul_out
    pop di
    pop si
    pop bp
    ret

; === MEMBER: OS_PLONG ===
extern _os_print_ulong
global _os_print_long
section .text
; void os_print_long(long v)  [bp+4]=lo, [bp+6]=hi
_os_print_long:
    push bp
    mov bp, sp
    mov ax, [bp + 4]
    mov dx, [bp + 6]
    test dx, dx
    jns .pl_pos
    push dx
    push ax
    mov al, '-'
    mov ah, 0x01
    int 0x21
    pop ax
    pop dx
    neg dx
    neg ax
    sbb dx, 0
.pl_pos:
    push dx
    push ax
    call _os_print_ulong
    add sp, 4
    pop bp
    ret

; === MEMBER: FAR_PK8 ===
global _far_peek8
section .text
; uint8_t far_peek8(uint16_t seg, uint16_t off)
_far_peek8:
    push bp
    mov bp, sp
    mov es, [bp + 4]
    mov bx, [bp + 6]
    mov al, [es:bx]
    xor ah, ah
    pop bp
    ret

; === MEMBER: FAR_PO8 ===
global _far_poke8
section .text
; void far_poke8(uint16_t seg, uint16_t off, uint8_t val)
_far_poke8:
    push bp
    mov bp, sp
    mov es, [bp + 4]
    mov bx, [bp + 6]
    mov al, [bp + 8]
    mov [es:bx], al
    pop bp
    ret

; === MEMBER: FAR_PK16 ===
global _far_peek16
section .text
; uint16_t far_peek16(uint16_t seg, uint16_t off)
_far_peek16:
    push bp
    mov bp, sp
    mov es, [bp + 4]
    mov bx, [bp + 6]
    mov ax, [es:bx]
    pop bp
    ret

; === MEMBER: FAR_PO16 ===
global _far_poke16
section .text
; void far_poke16(uint16_t seg, uint16_t off, uint16_t val)
_far_poke16:
    push bp
    mov bp, sp
    mov es, [bp + 4]
    mov bx, [bp + 6]
    mov ax, [bp + 8]
    mov [es:bx], ax
    pop bp
    ret

; === MEMBER: FAR_CPIN ===
global _far_copy_in
section .text
; void far_copy_in(void *dst, uint16_t src_seg, uint16_t src_off, uint16_t len)
_far_copy_in:
    push bp
    mov bp, sp
    push si
    push di
    push ds
    mov di, [bp + 4]
    mov ax, ds
    mov es, ax
    mov si, [bp + 8]
    mov cx, [bp + 10]
    mov ds, [bp + 6]
    rep movsb
    pop ds
    pop di
    pop si
    pop bp
    ret

; === MEMBER: FAR_CPOUT ===
global _far_copy_out
section .text
; void far_copy_out(uint16_t dst_seg, uint16_t dst_off, const void *src, uint16_t len)
_far_copy_out:
    push bp
    mov bp, sp
    push si
    push di
    mov es, [bp + 4]
    mov di, [bp + 6]
    mov si, [bp + 8]
    mov cx, [bp + 10]
    rep movsb
    pop di
    pop si
    pop bp
    ret

; === MEMBER: STRLEN ===
global _strlen
section .text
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

; === MEMBER: STRCMP ===
global _strcmp
section .text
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

; === MEMBER: STRCPY ===
global _strcpy
section .text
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

; === MEMBER: MEMSET ===
global _memset
section .text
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

; === MEMBER: MEMCPY ===
global _memcpy
section .text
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
