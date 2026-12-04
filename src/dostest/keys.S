# KEYS.COM: own INT 9 handler like a game, prints every scan code read
# from port 60h, the press or release and how many keys are held down.
# With the raw console keyboard of emu2-vm86 (EMU2_VGA=1 on the console)
# the releases come too, holding a key shows its repeated presses
# without a release. Esc ends it. Without the raw keyboard (terminal,
# tmux) only the presses come.
        .code16
        .text
        .globl _start
_start:
        sti
        mov     $msg, %dx
        mov     $0x09, %ah
        int     $0x21

        mov     $0x3509, %ax    # old INT 9 vector -> ES:BX
        int     $0x21
        mov     %bx, old9
        mov     %es, old9 + 2
        mov     $int9, %dx
        mov     $0x2509, %ax    # INT 9 -> int9, DS is our segment
        int     $0x21

main:   mov     $0x01, %ah      # the BIOS buffer is not used, drop its keys
        int     $0x16
        jz      0f
        xor     %ah, %ah
        int     $0x16
0:      mov     tail, %bx
        cmp     head, %bx
        jne     1f
        int     $0x28           # DOS idle, the interpreter has no HLT
        jmp     main
1:      mov     ring(%bx), %al
        inc     %bl             # 256 bytes ring
        mov     %bx, tail
        call    show
        cmp     $0x01, %al      # Esc pressed (the terminal keyboard has no releases)
        jne     main

        push    %ds
        lds     old9, %dx
        mov     $0x2509, %ax    # restore INT 9
        int     $0x21
        pop     %ds
        mov     $0x4c00, %ax
        int     $0x21

# Scan code in AL: "E0 48 down  held 1".
show:   push    %ax
        cmp     $0xe0, %al
        jne     1f
        movb    $1, e0
        pop     %ax
        ret
1:      cmpb    $0, e0
        je      2f
        push    %ax
        mov     $0xe0, %al
        call    hex
        mov     $' ', %dl
        call    putc
        pop     %ax
2:      push    %ax
        call    hex
        pop     %ax
        mov     %al, %bl        # BX = key index, E0 keys in 80h-FFh
        and     $0x7f, %bl
        xor     %bh, %bh
        cmpb    $0, e0
        je      3f
        or      $0x80, %bl
3:      movb    $0, e0
        test    $0x80, %al
        jnz     4f
        mov     $down, %dx
        cmpb    $0, held(%bx)
        jne     5f              # repeat of a held key
        movb    $1, held(%bx)
        incw    nheld
        jmp     5f
4:      mov     $up, %dx
        cmpb    $0, held(%bx)
        je      5f
        movb    $0, held(%bx)
        decw    nheld
5:      mov     $0x09, %ah
        int     $0x21
        mov     nheld, %ax
        call    print_dec
        mov     $crlf, %dx
        mov     $0x09, %ah
        int     $0x21
        pop     %ax
        ret

# AL -> two hex digits.
hex:    push    %ax
        shr     $4, %al
        call    1f
        pop     %ax
        and     $0x0f, %al
1:      add     $'0', %al
        cmp     $'9', %al
        jbe     2f
        add     $7, %al
2:      mov     %al, %dl
putc:   mov     $0x02, %ah
        int     $0x21
        ret

# INT 9: reads the scan code from port 60h, then chains to the old
# handler (the BIOS), like many games do.
int9:   push    %ax
        push    %bx
        in      $0x60, %al
        mov     %cs:head, %bx
        mov     %al, %cs:ring(%bx)
        inc     %bl
        mov     %bx, %cs:head
        pop     %bx
        pop     %ax
        ljmp    *%cs:old9

        .include "print.inc"

msg:    .ascii "Scan codes from port 60h, Esc ends.\r\n$"
down:   .ascii " down  held $"
up:     .ascii " up    held $"
crlf:   .ascii "\r\n$"

# Data, in the same section to keep the .COM file small.
old9:   .word 0, 0
head:   .word 0
tail:   .word 0
nheld:  .word 0
e0:     .byte 0
held:   .fill 256, 1, 0
ring:   .fill 256, 1, 0
