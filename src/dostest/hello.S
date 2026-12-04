# HELLO.EXE: MZ executable, prints a message using its own data segment.
        .code16
        .text
        .globl _start
_start:
        push    %cs
        pop     %ds
        mov     $msg, %dx
        mov     $0x09, %ah
        int     $0x21
        mov     $0x4c00, %ax
        int     $0x21
msg:    .ascii "Hello from HELLO.EXE\r\n$"
