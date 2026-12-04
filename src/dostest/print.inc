# print_str: DS:DX -> '$' terminated string
# print_dec: AX -> decimal
print_dec:
        push    %ax
        push    %bx
        push    %cx
        push    %dx
        mov     $10, %bx
        xor     %cx, %cx
1:      xor     %dx, %dx
        div     %bx
        push    %dx
        inc     %cx
        test    %ax, %ax
        jnz     1b
2:      pop     %dx
        add     $'0', %dl
        mov     $0x02, %ah
        int     $0x21
        loop    2b
        pop     %dx
        pop     %cx
        pop     %bx
        pop     %ax
        ret
