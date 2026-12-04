# VGA13.COM: mode 13h (320x200, 256 colors) on the real VGA card, run
# with EMU2_VGA=1 on the console. Sets the palette through the DAC ports,
# fills the video memory with diagonal stripes, prints a message through
# DOS (the video BIOS), waits for a key and returns to text mode.
        .code16
        .text
        .globl _start
_start:
        mov     $0x0013, %ax    # 320x200, 256 colors
        int     $0x10

        mov     $0x3c8, %dx     # DAC write index 0
        xor     %al, %al
        out     %al, %dx
        inc     %dx             # DAC data: R, G, B (0-63) for each color
        xor     %cx, %cx
1:      mov     %cl, %al
        shr     $2, %al
        out     %al, %dx        # red rises
        mov     %cl, %al
        not     %al
        shr     $2, %al
        out     %al, %dx        # green falls
        mov     %cl, %al
        shl     $2, %al
        and     $0x3f, %al
        out     %al, %dx        # blue repeats
        inc     %cl
        jnz     1b

        mov     $0xa000, %ax
        mov     %ax, %es
        xor     %di, %di
        cld
        xor     %bx, %bx        # y
2:      xor     %si, %si        # x
3:      mov     %si, %ax
        add     %bx, %ax        # color = x + y
        stosb
        inc     %si
        cmp     $320, %si
        jb      3b
        inc     %bx
        cmp     $200, %bx
        jb      2b

        mov     $msg, %dx
        mov     $0x09, %ah
        int     $0x21
        xor     %ah, %ah
        int     $0x16           # wait for a key
        mov     $0x0003, %ax    # back to text mode
        int     $0x10
        mov     $0x4c00, %ax
        int     $0x21
msg:    .ascii "VGA mode 13h, press a key$"
