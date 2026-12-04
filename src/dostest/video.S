# VIDEO.COM: writes to the text video memory directly, waits for a key.
        .code16
        .text
        .globl _start
_start:
        mov     $0x0003, %ax    # set 80x25 text mode, starts the video emulation
        int     $0x10
        mov     $0xb800, %ax
        mov     %ax, %es
        mov     $(10 * 160 + 20 * 2), %di
        mov     $text, %si
        mov     $0x1e, %ah      # yellow on blue
        cld
1:      lodsb
        test    %al, %al
        jz      2f
        stosw
        jmp     1b
2:      mov     $msg, %dx
        mov     $0x09, %ah
        int     $0x21
        xor     %ah, %ah
        int     $0x16           # wait for a key, AL = ASCII
        mov     %al, %dl
        mov     $0x02, %ah
        int     $0x21
        mov     $0x4c00, %ax
        int     $0x21
text:   .asciz " Direct write to B800:0000 "
msg:    .ascii "Press a key: $"
