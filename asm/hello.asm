; Sample standalone hobbyOS .BIN assembled natively with ASM.EXE
[BITS 16]
CPU 8086
ORG 0x0000

%include "defs.inc"

LF equ 10

start:
    mov si, banner
    call print_str

    ; Quick arithmetic & loop self-check: sum 1..10 = 55
    xor ax, ax
    mov cx, 10
.sum_loop:
    add ax, cx
    loop .sum_loop
    cmp ax, 55
    jne .fail

    mov si, ok_msg
    call print_str
    mov al, 0
    mov ah, SYS_EXIT
    int OS_INT

.fail:
    mov si, err_msg
    call print_str
    mov al, 1
    mov ah, SYS_EXIT
    int OS_INT

print_str:
    push ax
    push bx
    mov bx, si
    mov ah, SYS_PUTS
    int OS_INT
    pop bx
    pop ax
    ret

banner:  db "Hello from native hobbyOS ASM.EXE!", LF, 0
ok_msg:  db "8086 loop/ALU check: PASS (sum 1..10 = 55)", LF, 0
err_msg: db "8086 loop/ALU check: FAIL", LF, 0
