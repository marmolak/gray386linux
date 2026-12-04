# CPU386.COM: uses 32-bit registers (386+), works in emu2-vm86. The emu2
# interpreter only emulates a 186, it fails there.
        .code16
        .text
        .globl _start
_start:
        mov     $0x12345678, %eax
        add     %eax, %eax
        cmp     $0x2468acf0, %eax
        jne     bad
        mov     $ok, %dx
        jmp     out
bad:    mov     $fail, %dx
out:    mov     $0x09, %ah
        int     $0x21
        mov     $0x4c00, %ax
        int     $0x21
ok:     .ascii "CPU386: 32-bit registers OK\r\n$"
fail:   .ascii "CPU386: wrong result\r\n$"
