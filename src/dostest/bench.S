# BENCH.COM [n]: CPU loop timed with the BIOS tick counter (1 tick = 55 ms).
# Runs n * 65536 iterations of a 3 instruction loop, n defaults to 20.
        .code16
        .text
        .globl _start
_start:
        # Parse the decimal argument from the command tail in the PSP.
        mov     $0x81, %si
        xor     %bx, %bx
        cld
1:      lodsb
        cmp     $' ', %al
        je      1b
2:      sub     $'0', %al
        cmp     $9, %al
        ja      3f
        xor     %ah, %ah
        imul    $10, %bx, %bx
        add     %ax, %bx
        lodsb
        jmp     2b
3:      test    %bx, %bx
        jnz     4f
        mov     $20, %bx
4:      mov     %bx, count

        mov     %bx, %ax
        call    print_dec
        mov     $msg_start, %dx
        mov     $0x09, %ah
        int     $0x21

        xor     %ah, %ah
        int     $0x1a           # CX:DX = ticks
        mov     %dx, start

        mov     count, %si
outer:  xor     %cx, %cx
inner:  add     %cx, %ax
        xor     %bx, %ax
        loop    inner
        dec     %si
        jnz     outer

        xor     %ah, %ah
        int     $0x1a
        sub     start, %dx

        mov     %dx, %ax
        call    print_dec
        mov     $msg_ticks, %dx
        mov     $0x09, %ah
        int     $0x21
        mov     $0x4c00, %ax
        int     $0x21

        .include "print.inc"

start:  .word 0
count:  .word 0
msg_start: .ascii " x 65536 loop iterations...\r\n$"
msg_ticks: .ascii " ticks (x 55 ms)\r\n$"
