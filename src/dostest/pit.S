# PIT.COM: programs the PIT channel 0 to several rates, like games do,
# and counts its own INT 8 (IRQ 0) for 36 BIOS ticks (about 2 s, the
# BIOS tick counter at 0:046Ch follows the real time in emu2). Prints the
# rate set and the measured one, in Hz. Then restores 18.2 Hz.
        .code16
        .text
        .globl _start
_start:
        sti
        mov     $msg, %dx
        mov     $0x09, %ah
        int     $0x21

        mov     $0x3508, %ax    # old INT 8 vector -> ES:BX
        int     $0x21
        mov     %bx, old8
        mov     %es, old8 + 2
        mov     $int8, %dx
        mov     $0x2508, %ax
        int     $0x21

        mov     $rates, %si
next:   lodsw                   # PIT divisor, 0 ends
        test    %ax, %ax
        jz      done
        mov     %ax, %cx
        call    setpit
        lodsw                   # rate in Hz for the message
        call    print_dec
        mov     $hz, %dx
        mov     $0x09, %ah
        int     $0x21

        xor     %ax, %ax
        mov     %ax, %es
        mov     %es:0x46c, %bx  # wait for the start of a BIOS tick
1:      cmp     %es:0x46c, %bx
        je      1b
        mov     %es:0x46c, %bx
        cli
        movw    $0, count
        sti
2:      mov     %es:0x46c, %ax  # 36 BIOS ticks = 1.977 s
        sub     %bx, %ax
        cmp     $36, %ax
        jb      2b
        cli
        mov     count, %ax
        sti
        mov     $1000, %cx      # Hz = count * 1000 / 1977
        mul     %cx
        mov     $1977, %cx
        div     %cx
        call    print_dec
        mov     $crlf, %dx
        mov     $0x09, %ah
        int     $0x21
        jmp     next

done:   xor     %cx, %cx        # 65536: 18.2 Hz
        call    setpit
        push    %ds
        lds     old8, %dx
        mov     $0x2508, %ax
        int     $0x21
        pop     %ds
        mov     $0x4c00, %ax
        int     $0x21

# PIT channel 0, mode 3, divisor CX.
setpit: cli
        mov     $0x36, %al
        out     %al, $0x43
        mov     %cl, %al
        out     %al, $0x40
        mov     %ch, %al
        out     %al, $0x40
        sti
        ret

# INT 8: counts, ends the interrupt itself, doesn't chain (the BIOS time
# comes from the real clock in emu2).
int8:   incw    %cs:count
        push    %ax
        mov     $0x20, %al
        out     %al, $0x20
        pop     %ax
        iret

        .include "print.inc"

msg:    .ascii "PIT channel 0 rate set -> IRQ 0 measured\r\n$"
hz:     .ascii " Hz -> $"
crlf:   .ascii " Hz\r\n$"
        # divisor, rate in Hz
rates:  .word 0xffff, 18
        .word 17045, 70
        .word 8523, 140
        .word 2386, 500
        .word 1193, 1000
        .word 0
old8:   .word 0, 0
count:  .word 0
