; Copyright (C) 2026 Benoit Colson
; SPDX-License-Identifier: GPL-3.0-or-later
;
; HOBX (hobbyOS 16-bit 286 Protected-Mode Extender) — Assembly Engine.
; Small Model (_TEXT + DGROUP), 8086-safe startup, 286 Ring 0 / Ring 3 switcher,
; dual 286 (CMOS+KBC) / 386+ (CR0.PE) real-mode reflection, PIC remapping,
; XMS 2.0 interface, IDT exception/IRQ/syscall gates, and safe selector copy.

[BITS 16]
CPU 8086

extern _app_main
extern _hobx_int21_dispatch
extern _hobx_int31_dispatch
extern _hobx_int33_dispatch

GDT_R0_CS_SEL  equ 0x08
GDT_R0_DS_SEL  equ 0x10
GDT_TSS_SEL    equ 0x18
GDT_LDT_SEL    equ 0x20
GDT_BDA_R0_SEL equ 0x28

HOBX_EXIT_NORMAL equ 1
HOBX_EXIT_FAULT  equ 2

group DGROUP _DATA CONST _BSS STACK

; ============================================================================
; 8086-Safe Entry Point & XMS 2.0 Real-Mode Helpers
; ============================================================================
section _TEXT class=CODE

global _ustart
global _cstart_
_ustart:
_cstart_:
    cld
    ; ES = psp_seg from hobbyOS MZ loader
    mov ax, DGROUP
    mov ds, ax
    mov ss, ax
    mov sp, stack_top

    ; MS-DOS safety guard
    xor bx, bx
    mov ax, 0x3000
    int 0x21
    test al, al
    jz .on_hobbyos

    mov dx, msg_not_dos
    mov ah, 0x09
    int 0x21
    mov ax, 0x4C01
    int 0x21

.on_hobbyos:
    ; Copy command-line args from PSP:0x0080 into __user_args
    xor ch, ch
    mov cl, [es:0x0080]
    mov si, 0x0081
    mov di, __user_args
    jcxz .no_args
.copy_args:
    mov al, [es:si]
    inc si
    mov [di], al
    inc di
    loop .copy_args
.no_args:
    mov byte [di], 0

    ; Save real-mode CS and DS (also store DS in _TEXT for PM->RM resume)
    mov ax, cs
    mov [_hobx_r0_cs_rm], ax
    mov ax, ds
    mov [_hobx_r0_ds_rm], ax
    mov [cs:_rm_ds_in_cs], ax

    ; Shrink MCB down to stack_top
    mov ax, stack_top
    add ax, 15
    jc .skip_shrink
    mov cl, 4
    shr ax, cl
    mov bx, es
    mov cx, ds
    sub cx, bx
    add cx, ax
    mov ah, 0x33            ; SYS_MEM_RESIZE
    int 0x21
.skip_shrink:

    call _app_main
    mov ah, 0x00            ; SYS_EXIT
    int 0x21
.hang:
    hlt
    jmp .hang

; Stored inside _TEXT while in real mode so PM->RM resume can recover DGROUP
_rm_ds_in_cs: dw 0

; ----------------------------------------------------------------------------
; XMS 2.0 Real-Mode Helpers (INT 0x2F AX=0x4300 / 0x4310)
; ----------------------------------------------------------------------------

; int hobx_xms_detect(void) -> 1 if present, 0 if not
global _hobx_xms_detect
_hobx_xms_detect:
    push bx
    push es
    mov ax, 0x4300
    int 0x2F
    cmp al, 0x80
    jne .no_xms
    mov ax, 0x4310
    int 0x2F
    mov [_xms_entry_off], bx
    mov [_xms_entry_seg], es
    mov ax, 1
    pop es
    pop bx
    ret
.no_xms:
    xor ax, ax
    pop es
    pop bx
    ret

; uint16_t hobx_xms_query_largest(uint16_t *total_free_kb)
global _hobx_xms_query_largest
_hobx_xms_query_largest:
    push bp
    mov bp, sp
    push bx
    mov ah, 0x08
    call far [_xms_entry_off]
    mov bx, [bp+4]
    test bx, bx
    jz .no_tot
    mov [bx], dx
.no_tot:
    pop bx
    pop bp
    ret

; uint16_t hobx_xms_alloc(uint16_t size_kb) -> handle or 0
global _hobx_xms_alloc
_hobx_xms_alloc:
    push bp
    mov bp, sp
    push bx
    mov dx, [bp+4]
    mov ah, 0x09
    call far [_xms_entry_off]
    test ax, ax
    jz .fail
    mov ax, dx
    pop bx
    pop bp
    ret
.fail:
    xor ax, ax
    pop bx
    pop bp
    ret

; int hobx_xms_lock(uint16_t handle, uint32_t *phys_addr) -> 0 ok, -1 err
global _hobx_xms_lock
_hobx_xms_lock:
    push bp
    mov bp, sp
    push bx
    push si
    mov dx, [bp+4]
    mov ah, 0x0C
    call far [_xms_entry_off]
    test ax, ax
    jz .fail
    mov si, [bp+6]
    mov [si], bx            ; low 16 bits
    mov [si+2], dx          ; high 16 bits
    xor ax, ax
    pop si
    pop bx
    pop bp
    ret
.fail:
    mov ax, -1
    pop si
    pop bx
    pop bp
    ret

; int hobx_xms_unlock(uint16_t handle)
global _hobx_xms_unlock
_hobx_xms_unlock:
    push bp
    mov bp, sp
    push bx
    mov dx, [bp+4]
    mov ah, 0x0D
    call far [_xms_entry_off]
    test ax, ax
    jz .fail
    xor ax, ax
    pop bx
    pop bp
    ret
.fail:
    mov ax, -1
    pop bx
    pop bp
    ret

; int hobx_xms_free(uint16_t handle)
global _hobx_xms_free
_hobx_xms_free:
    push bp
    mov bp, sp
    push bx
    mov dx, [bp+4]
    mov ah, 0x0A
    call far [_xms_entry_off]
    test ax, ax
    jz .fail
    xor ax, ax
    pop bx
    pop bp
    ret
.fail:
    mov ax, -1
    pop bx
    pop bp
    ret

; int hobx_xms_enable_a20(void) -> 1 ok, 0 fail
global _hobx_xms_enable_a20
_hobx_xms_enable_a20:
    push bx
    mov ah, 0x03            ; Global Enable A20
    call far [_xms_entry_off]
    pop bx
    ret

; int hobx_xms_move(const os_xms_move_t *req)
global _hobx_xms_move
_hobx_xms_move:
    push bp
    mov bp, sp
    push bx
    push si
    mov si, [bp+4]
    mov ah, 0x0B
    call far [_xms_entry_off]
    test ax, ax
    jz .fail
    xor ax, ax
    pop si
    pop bx
    pop bp
    ret
.fail:
    mov ax, -1
    pop si
    pop bx
    pop bp
    ret

; ============================================================================
; 80286 Protected-Mode Engine (Only executed when CPU >= 80286)
; ============================================================================
CPU 286

; ----------------------------------------------------------------------------
; 8259A PIC Remap Helper (AL = master base, AH = slave base)
; Preserves current IMR masks.
; ----------------------------------------------------------------------------
pic_remap:
    push bx
    push ax
    in al, 0x21
    mov bl, al              ; save master mask
    in al, 0xA1
    mov bh, al              ; save slave mask
    pop ax

    push ax
    mov al, 0x11            ; ICW1: edge-triggered, cascade, ICW4 needed
    out 0x20, al
    jmp $+2
    out 0xA0, al
    jmp $+2
    pop ax

    out 0x21, al            ; ICW2: master vector base
    jmp $+2
    mov al, ah
    out 0xA1, al            ; ICW2: slave vector base
    jmp $+2

    mov al, 0x04            ; ICW3: slave on IRQ2
    out 0x21, al
    jmp $+2
    mov al, 0x02            ; ICW3: cascade identity 2
    out 0xA1, al
    jmp $+2

    mov al, 0x01            ; ICW4: 8086 mode
    out 0x21, al
    jmp $+2
    out 0xA1, al
    jmp $+2

    mov al, bl
    out 0x21, al            ; restore master mask
    jmp $+2
    mov al, bh
    out 0xA1, al            ; restore slave mask
    jmp $+2

    pop bx
    ret

; ----------------------------------------------------------------------------
; Helper: Set IDT gate (DI = vector * 8, AX = offset, BL = access)
; ----------------------------------------------------------------------------
set_idt_gate:
    mov [_hobx_idt + di + 0], ax
    mov word [_hobx_idt + di + 2], GDT_R0_CS_SEL
    mov byte [_hobx_idt + di + 4], 0
    mov [_hobx_idt + di + 5], bl
    mov word [_hobx_idt + di + 6], 0
    ret

; void hobx_init_idt_gates(void)
global _hobx_init_idt_gates
_hobx_init_idt_gates:
    push bx
    push di
    push si
    push cx

    ; Zero entire IDT first
    mov di, _hobx_idt
    mov cx, 96 * 4
    xor ax, ax
    push es
    push ds
    pop es
    rep stosw
    pop es

    ; Install exception gates 0x00..0x10 (DPL=0, 286 Int Gate = 0x86)
    mov bl, 0x86
    mov si, exc_stub_table
    xor di, di
    mov cx, 17
.exc_loop:
    mov ax, [cs:si]
    call set_idt_gate
    add si, 2
    add di, 8
    loop .exc_loop

    ; Software Interrupt Gates (DPL=3, 286 Int Gate = 0xE6)
    mov bl, 0xE6
    mov di, 0x21 * 8
    mov ax, isr_int21
    call set_idt_gate

    mov di, 0x31 * 8
    mov ax, isr_int31
    call set_idt_gate

    mov di, 0x33 * 8
    mov ax, isr_int33
    call set_idt_gate

    ; Hardware IRQ Gates (Master PIC -> 0x50..0x57, Slave PIC -> 0x58..0x5F)
    mov bl, 0x86
    mov di, 0x50 * 8
    mov ax, isr_irq0
    call set_idt_gate

    mov di, 0x51 * 8
    mov ax, isr_irq1
    call set_idt_gate

    mov di, 0x52 * 8
    mov cx, 6
    mov ax, isr_irq_master_eoi
.m_irq:
    call set_idt_gate
    add di, 8
    loop .m_irq

    mov di, 0x58 * 8
    mov cx, 8
    mov ax, isr_irq_slave_eoi
.s_irq:
    call set_idt_gate
    add di, 8
    loop .s_irq

    pop cx
    pop si
    pop di
    pop bx
    ret

; ----------------------------------------------------------------------------
; void hobx_run_ring3(uint16_t cs3, uint16_t ip3,
;                     uint16_t ss3, uint16_t sp3, uint16_t ds3)
; Enters 286 Protected Mode and launches the Ring 3 NE app.
; Returns to caller in Real Mode when app calls SYS_EXIT or faults.
; ----------------------------------------------------------------------------
global _hobx_run_ring3
_hobx_run_ring3:
    push bp
    mov bp, sp
    push bx
    push si
    push di
    push ds
    push es

    ; Save Ring 3 launch parameters in DGROUP
    mov ax, [bp+4]
    mov [_r3_init_cs], ax
    mov ax, [bp+6]
    mov [_r3_init_ip], ax
    mov ax, [bp+8]
    mov [_r3_init_ss], ax
    mov ax, [bp+10]
    mov [_r3_init_sp], ax
    mov ax, [bp+12]
    mov [_r3_init_ds], ax

    ; Save real-mode return SP so _hobx_leave_pm returns right here
    mov [_rm_return_sp], sp

    cli
    ; Save original PIC masks
    in al, 0x21
    mov [_saved_pic1_mask], al
    in al, 0xA1
    mov [_saved_pic2_mask], al

    ; Remap PICs to 0x50 / 0x58
    mov al, 0x50
    mov ah, 0x58
    call pic_remap

    ; Initialize TSS for Ring 3 -> Ring 0 stack switching
    mov word [_hobx_tss + 2], r0_stack_top     ; sp0
    mov word [_hobx_tss + 4], GDT_R0_DS_SEL    ; ss0
    mov word [_hobx_tss + 42], GDT_LDT_SEL     ; ldt
    mov byte [_hobx_gdt + GDT_TSS_SEL + 5], 0x81 ; Available 286 TSS

    ; Load GDTR & IDTR, enter 286 Protected Mode
    lgdt [_hobx_gdtr]
    lidt [_hobx_idtr]
    smsw ax
    or ax, 1
    lmsw ax
    jmp GDT_R0_CS_SEL:.in_pm

.in_pm:
    mov ax, GDT_R0_DS_SEL
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, r0_stack_top

    mov ax, GDT_TSS_SEL
    ltr ax
    mov ax, GDT_LDT_SEL
    lldt ax

    ; Build Ring 3 IRET frame on Ring 0 stack: SS3, SP3, FLAGS(IOPL=3,IF=1), CS3, IP3
    push word [_r3_init_ss]
    push word [_r3_init_sp]
    push word 0x3202            ; IOPL=3, IF=1, bit1=1
    push word [_r3_init_cs]
    push word [_r3_init_ip]

    mov ax, [_r3_init_ds]
    mov ds, ax
    mov es, ax
    xor ax, ax
    xor bx, bx
    xor cx, cx
    xor dx, dx
    xor si, si
    xor di, di
    xor bp, bp
    iret                        ; Drop into Ring 3!

; Resumed here in Real Mode when _hobx_leave_pm finishes
.rm_exit_done:
    mov sp, [_rm_return_sp]
    ; Restore original PIC masks & enable interrupts
    mov al, [_saved_pic1_mask]
    out 0x21, al
    mov al, [_saved_pic2_mask]
    out 0xA1, al
    sti

    pop es
    pop ds
    pop di
    pop si
    pop bx
    pop bp
    ret

; ----------------------------------------------------------------------------
; Internal PM -> Real Mode transition (jumps to [_rm_target_off] in Real Mode)
; Must be called in Ring 0 PM with DS = GDT_R0_DS_SEL and CLI.
; ----------------------------------------------------------------------------
pm_switch_to_rm:
    cli
    ; Restore standard PC/AT PIC mapping (0x08 / 0x70)
    mov al, 0x08
    mov ah, 0x70
    call pic_remap

    ; Load Real-Mode IDTR (base 0, limit 0x03FF)
    lidt [_rm_idtr]

    cmp byte [_hobx_is_386], 0
    je .exit_via_286_reset

    ; --- Fast 386+ Path: Clear CR0.PE directly ---
    mov ax, GDT_R0_DS_SEL
    mov ds, ax
    mov es, ax
    mov ss, ax
    ; Prepare far jump target [off, seg] in DGROUP before clearing PE
    mov ax, .rm_land_386
    mov [_rm_far_off], ax
    mov ax, [_hobx_r0_cs_rm]
    mov [_rm_far_seg], ax

    db 0x0F, 0x20, 0xC0         ; mov eax, cr0
    and al, 0xFE                ; clear PE
    db 0x0F, 0x22, 0xC0         ; mov cr0, eax
    jmp far [_rm_far_off]

.rm_land_386:
    mov ax, [cs:_rm_ds_in_cs]
    mov ds, ax
    mov es, ax
    mov ss, ax
    jmp word [_rm_target_off]

    ; --- Authentic 80286 Path: CMOS 0x0F=0x0A + 0040:0067 + KBC 0x64/0xFE ---
.exit_via_286_reset:
    mov ax, GDT_BDA_R0_SEL
    mov es, ax
    mov word [es:0x0067], .rm_land_286
    mov ax, [_hobx_r0_cs_rm]
    mov word [es:0x0069], ax

    ; Write shutdown status 0x0A (jump to 0040:0067, no EOI) with NMI disabled
    mov al, 0x8F
    out 0x70, al
    jmp $+2
    mov al, 0x0A
    out 0x71, al
    jmp $+2

    ; Pulse Keyboard Controller CPU Reset line
.kbc_wait:
    in al, 0x64
    test al, 0x02
    jnz .kbc_wait
    mov al, 0xFE
    out 0x64, al
.kbc_hlt:
    hlt
    jmp .kbc_hlt

.rm_land_286:
    cli
    ; Re-enable NMI by reading CMOS status with bit 7 clear
    mov al, 0x0F
    out 0x70, al
    jmp $+2
    in al, 0x71
    jmp $+2

    mov ax, [cs:_rm_ds_in_cs]
    mov ds, ax
    mov es, ax
    mov ss, ax
    jmp word [_rm_target_off]

; ----------------------------------------------------------------------------
; void hobx_leave_pm(void)
; Called from Ring 0 PM (on SYS_EXIT or exception). Never returns to PM;
; returns directly out of _hobx_run_ring3 in Real Mode.
; ----------------------------------------------------------------------------
global _hobx_leave_pm
_hobx_leave_pm:
    cli
    mov ax, GDT_R0_DS_SEL
    mov ds, ax
    mov es, ax
    mov word [_rm_target_off], _hobx_run_ring3.rm_exit_done
    jmp pm_switch_to_rm

; ----------------------------------------------------------------------------
; void hobx_rm_int(uint8_t int_no, rm_regs_t *regs)
; Called from Ring 0 PM. Drops to Real Mode, executes INT (0x21/0x33/0x09/0x10),
; returns to Ring 0 PM with updated regs.
; ----------------------------------------------------------------------------
global _hobx_rm_int
_hobx_rm_int:
    push bp
    mov bp, sp
    push bx
    push si
    push di
    push ds
    push es

    mov ax, GDT_R0_DS_SEL
    mov ds, ax
    mov es, ax

    mov al, [bp+4]
    mov [_rm_call_intno], al
    mov ax, [bp+6]
    mov [_rm_call_regs_ptr], ax

    mov [_pm_saved_sp], sp
    mov word [_rm_target_off], .do_rm_int
    jmp pm_switch_to_rm

.do_rm_int:
    mov sp, rm_int_stack_top
    mov si, [_rm_call_regs_ptr]
    mov ax, [si+0]
    mov bx, [si+2]
    mov cx, [si+4]
    mov dx, [si+6]
    mov di, [si+10]
    mov bp, [si+12]
    push word [si+14]           ; ds
    push word [si+16]           ; es
    push word [si+8]            ; si
    pop si
    pop es
    pop ds

    cmp byte [cs:_rm_int_dummy], 0  ; (placeholder not used; branch via DS? Wait: DS was loaded!)
    ; Save DS temporarily to dispatch int_no safely using CS-relative or stack
    push bp
    push ds
    mov bp, [cs:_rm_ds_in_cs]
    mov ds, bp
    mov bp, 0
    cmp byte [_rm_call_intno], 0x21
    je .call_21
    cmp byte [_rm_call_intno], 0x33
    je .call_33
    cmp byte [_rm_call_intno], 0x09
    je .call_09
    cmp byte [_rm_call_intno], 0x10
    je .call_10
    pop ds
    pop bp
    jmp .after_int

.call_21:
    pop ds
    pop bp
    sti
    int 0x21
    jmp .after_int

.call_33:
    pop ds
    pop bp
    sti
    int 0x33
    jmp .after_int

.call_09:
    pop ds
    pop bp
    cli
    int 0x09
    jmp .after_int

.call_10:
    pop ds
    pop bp
    sti
    int 0x10

.after_int:
    cli
    pushf
    push ds
    push es
    push si
    push bp
    mov bp, [cs:_rm_ds_in_cs]
    mov ds, bp
    mov si, [_rm_call_regs_ptr]
    mov [si+0], ax
    mov [si+2], bx
    mov [si+4], cx
    mov [si+6], dx
    mov [si+10], di
    pop word [si+12]            ; bp
    pop word [si+8]             ; si
    pop word [si+16]            ; es
    pop word [si+14]            ; ds
    pop word [si+18]            ; flags

    ; Ensure A20 is enabled before re-entering Protected Mode
    ; (Some 286 BIOSes disable A20 on INT 0x15 AH=0x87 or KBC warm reset)
    mov ah, 0x03
    call far [_xms_entry_off]
    cli

    ; Re-enter 286 Protected Mode
    mov al, 0x50
    mov ah, 0x58
    call pic_remap

    mov byte [_hobx_gdt + GDT_TSS_SEL + 5], 0x81 ; Clear TSS busy bit!
    lgdt [_hobx_gdtr]
    lidt [_hobx_idtr]
    smsw ax
    or ax, 1
    lmsw ax
    jmp GDT_R0_CS_SEL:.back_in_pm

.back_in_pm:
    mov ax, GDT_R0_DS_SEL
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, [_pm_saved_sp]

    mov ax, GDT_TSS_SEL
    ltr ax
    mov ax, GDT_LDT_SEL
    lldt ax

    pop es
    pop ds
    pop di
    pop si
    pop bx
    pop bp
    ret

_rm_int_dummy: db 0

; ----------------------------------------------------------------------------
; Safe Ring 3 Selector Copy Helpers (Ring 0 PM)
; Validates RPL==3, VERR/VERW, and LSL limit before accessing Ring 3 memory.
; ----------------------------------------------------------------------------

; int hobx_copy_from_sel(void *dst_near, uint16_t src_sel, uint16_t src_off, uint16_t len)
global _hobx_copy_from_sel
_hobx_copy_from_sel:
    push bp
    mov bp, sp
    push bx
    push si
    push di
    push ds
    push es

    mov cx, [bp+10]             ; len
    jcxz .ok_zero
    mov ax, [bp+6]              ; src_sel
    mov dx, ax
    and dx, 3
    cmp dx, 3
    jne .fail
    verr ax
    jnz .fail
    lsl dx, ax                  ; dx = segment limit
    jnz .fail
    mov si, [bp+8]              ; src_off
    mov bx, si
    add bx, cx
    dec bx
    jc .fail                    ; wrapped past 64 KB
    cmp bx, dx
    ja .fail

    mov di, [bp+4]              ; dst_near in DGROUP
    mov bx, GDT_R0_DS_SEL
    mov es, bx
    mov ds, ax
    cld
    rep movsb
.ok_zero:
    xor ax, ax
    pop es
    pop ds
    pop di
    pop si
    pop bx
    pop bp
    ret
.fail:
    mov ax, -1
    pop es
    pop ds
    pop di
    pop si
    pop bx
    pop bp
    ret

; int hobx_copy_to_sel(uint16_t dst_sel, uint16_t dst_off, const void *src_near, uint16_t len)
global _hobx_copy_to_sel
_hobx_copy_to_sel:
    push bp
    mov bp, sp
    push bx
    push si
    push di
    push ds
    push es

    mov cx, [bp+10]             ; len
    jcxz .ok_zero
    mov ax, [bp+4]              ; dst_sel
    mov dx, ax
    and dx, 3
    cmp dx, 3
    jne .fail
    verw ax
    jnz .fail
    lsl dx, ax
    jnz .fail
    mov di, [bp+6]              ; dst_off
    mov bx, di
    add bx, cx
    dec bx
    jc .fail
    cmp bx, dx
    ja .fail

    mov si, [bp+8]              ; src_near in DGROUP
    mov bx, GDT_R0_DS_SEL
    mov ds, bx
    mov es, ax
    cld
    rep movsb
.ok_zero:
    xor ax, ax
    pop es
    pop ds
    pop di
    pop si
    pop bx
    pop bp
    ret
.fail:
    mov ax, -1
    pop es
    pop ds
    pop di
    pop si
    pop bx
    pop bp
    ret

; int hobx_copy_str_from_sel(char *dst_near, uint16_t max_len, uint16_t src_sel, uint16_t src_off)
; Returns copied length (excluding NUL) or -1 on invalid selector.
global _hobx_copy_str_from_sel
_hobx_copy_str_from_sel:
    push bp
    mov bp, sp
    push bx
    push si
    push di
    push ds
    push es

    mov cx, [bp+6]              ; max_len
    cmp cx, 1
    jb .fail
    dec cx                      ; leave room for NUL
    mov ax, [bp+8]              ; src_sel
    mov dx, ax
    and dx, 3
    cmp dx, 3
    jne .fail
    verr ax
    jnz .fail
    lsl dx, ax                  ; dx = limit
    jnz .fail

    mov si, [bp+10]             ; src_off
    mov di, [bp+4]              ; dst_near
    mov bx, GDT_R0_DS_SEL
    mov es, bx
    mov ds, ax
    xor bx, bx                  ; count
.sloop:
    cmp si, dx
    ja .sdone
    mov al, [si]
    test al, al
    jz .sdone
    cmp bx, cx
    jae .sdone
    mov [es:di], al
    inc si
    inc di
    inc bx
    jmp .sloop
.sdone:
    mov byte [es:di], 0
    mov ax, bx
    pop es
    pop ds
    pop di
    pop si
    pop bx
    pop bp
    ret
.fail:
    mov ax, -1
    pop es
    pop ds
    pop di
    pop si
    pop bx
    pop bp
    ret

; ============================================================================
; Ring 0 IDT Interrupt, IRQ, and Exception Stubs
; ============================================================================

; Uniform register frame layout (matches pm_regs_t in hobx.h):
; [sp+0] es, ds, di, si, bp, bx, dx, cx, ax, vec, err_code, ip, cs, flags, (sp3, ss3)

isr_int21:
    push word 0                 ; dummy err_code
    push word 0x21              ; vec
    push ax
    push cx
    push dx
    push bx
    push bp
    push si
    push di
    push ds
    push es
    mov ax, GDT_R0_DS_SEL
    mov ds, ax
    mov es, ax
    mov ax, sp
    push ax
    call _hobx_int21_dispatch
    add sp, 2
    pop es
    pop ds
    pop di
    pop si
    pop bp
    pop bx
    pop dx
    pop cx
    pop ax
    add sp, 4                   ; drop vec + err_code
    iret

isr_int31:
    push word 0
    push word 0x31
    push ax
    push cx
    push dx
    push bx
    push bp
    push si
    push di
    push ds
    push es
    mov ax, GDT_R0_DS_SEL
    mov ds, ax
    mov es, ax
    mov ax, sp
    push ax
    call _hobx_int31_dispatch
    add sp, 2
    pop es
    pop ds
    pop di
    pop si
    pop bp
    pop bx
    pop dx
    pop cx
    pop ax
    add sp, 4
    iret

isr_int33:
    push word 0
    push word 0x33
    push ax
    push cx
    push dx
    push bx
    push bp
    push si
    push di
    push ds
    push es
    mov ax, GDT_R0_DS_SEL
    mov ds, ax
    mov es, ax
    mov ax, sp
    push ax
    call _hobx_int33_dispatch
    add sp, 2
    pop es
    pop ds
    pop di
    pop si
    pop bp
    pop bx
    pop dx
    pop cx
    pop ax
    add sp, 4
    iret

; Native Protected-Mode IRQ 0 (18.2 Hz Timer) — zero real-mode switches!
isr_irq0:
    push ax
    push ds
    mov ax, GDT_BDA_R0_SEL
    mov ds, ax
    add word [0x006C], 1
    adc word [0x006E], 0
    cmp word [0x006E], 0x0018
    jne .done_tick
    cmp word [0x006C], 0x00B0
    jb .done_tick
    mov word [0x006C], 0
    mov word [0x006E], 0
    mov byte [0x0070], 1
.done_tick:
    mov al, 0x20
    out 0x20, al
    pop ds
    pop ax
    iret

; IRQ 1 (Keyboard) — reflect to hobbyOS real-mode INT 0x09 ISR
isr_irq1:
    push ax
    push cx
    push dx
    push bx
    push bp
    push si
    push di
    push ds
    push es
    mov ax, GDT_R0_DS_SEL
    mov ds, ax
    mov es, ax
    mov ax, _irq1_rm_regs
    push ax
    push word 0x09
    call _hobx_rm_int
    add sp, 4
    pop es
    pop ds
    pop di
    pop si
    pop bp
    pop bx
    pop dx
    pop cx
    pop ax
    iret

isr_irq_master_eoi:
    push ax
    mov al, 0x20
    out 0x20, al
    pop ax
    iret

isr_irq_slave_eoi:
    push ax
    mov al, 0x20
    out 0xA0, al
    out 0x20, al
    pop ax
    iret

; Exception Stubs 0x00..0x10
%macro EXC_NOERR 1
exc_%1:
    push word 0
    push word %1
    jmp exc_common
%endmacro

%macro EXC_ERR 1
exc_%1:
    push word %1
    jmp exc_common
%endmacro

EXC_NOERR 0
EXC_NOERR 1
EXC_NOERR 2
EXC_NOERR 3
EXC_NOERR 4
EXC_NOERR 5
EXC_NOERR 6
EXC_NOERR 7
EXC_ERR   8
EXC_NOERR 9
EXC_ERR   10
EXC_ERR   11
EXC_ERR   12
EXC_ERR   13
EXC_ERR   14
EXC_NOERR 15
EXC_NOERR 16

exc_stub_table:
    dw exc_0, exc_1, exc_2, exc_3, exc_4, exc_5, exc_6, exc_7
    dw exc_8, exc_9, exc_10, exc_11, exc_12, exc_13, exc_14, exc_15, exc_16

exc_common:
    push ax
    push cx
    push dx
    push bx
    push bp
    push si
    push di
    push ds
    push es
    mov ax, GDT_R0_DS_SEL
    mov ds, ax
    mov es, ax

    ; Copy 16-word pm_regs_t from stack into _hobx_fault_regs
    mov si, sp
    mov di, _hobx_fault_regs
    mov cx, 16
    cld
    rep movsw

    mov byte [_hobx_exit_reason], HOBX_EXIT_FAULT
    mov al, [_hobx_fault_regs + 18] ; vec
    add al, 128
    mov [_hobx_exit_code], al
    jmp _hobx_leave_pm

; ============================================================================
; Data, Tables, Bounce Buffer, and Stacks (DGROUP)
; ============================================================================
section _DATA class=DATA align=16
    dw 0x0000
    dw 0x4248                   ; 'HB' compact args signature
    dw __user_args
__user_args:
    times 256 db 0

_rm_idtr:
    dw 0x03FF                   ; limit 1023
    dw 0x0000                   ; base low
    db 0x00                     ; base hi
    db 0x00

global _hobx_is_386
_hobx_is_386:      db 0
global _hobx_exit_reason
_hobx_exit_reason: db 0
global _hobx_exit_code
_hobx_exit_code:   db 0

global _hobx_r0_cs_rm
_hobx_r0_cs_rm:    dw 0
global _hobx_r0_ds_rm
_hobx_r0_ds_rm:    dw 0

_xms_entry_off:    dw 0
_xms_entry_seg:    dw 0
_rm_return_sp:     dw 0
_pm_saved_sp:      dw 0
_rm_target_off:    dw 0
_rm_far_off:       dw 0
_rm_far_seg:       dw 0
_rm_call_intno:    db 0
_saved_pic1_mask:  db 0
_saved_pic2_mask:  db 0
_rm_call_regs_ptr: dw 0
_r3_init_cs:       dw 0
_r3_init_ip:       dw 0
_r3_init_ss:       dw 0
_r3_init_sp:       dw 0
_r3_init_ds:       dw 0

section CONST class=CONST
msg_not_dos:
    db "This program requires hobbyOS.", 0x0D, 0x0A, "$"

section _BSS class=BSS align=16
global _hobx_gdt
_hobx_gdt:         resb 9 * 8
global _hobx_ldt
_hobx_ldt:         resb 256 * 8
global _hobx_idt
_hobx_idt:         resb 96 * 8
global _hobx_tss
_hobx_tss:         resb 44
global _hobx_gdtr
_hobx_gdtr:        resb 6
global _hobx_idtr
_hobx_idtr:        resb 6
global _hobx_fault_regs
_hobx_fault_regs:  resb 32
_irq1_rm_regs:     resb 20
global _hobx_bounce
_hobx_bounce:      resb 4096

section STACK class=STACK
r0_stack_bottom:
    resb 3072
r0_stack_top:
rm_int_stack_bottom:
    resb 2048
rm_int_stack_top:
stack_bottom:
    resb 4096
stack_top:
