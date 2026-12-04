#!/usr/bin/env bash
#
# mkexe.sh in.bin out.exe
#
# Wraps a flat 16-bit binary (entry at offset 0, CS-relative) in a
# minimal MZ header: no relocations, 256 bytes of stack after the code.

set -e

word() {
    printf "\\x$(printf %02x $(($1 & 255)))\\x$(printf %02x $((($1 >> 8) & 255)))"
}

code_size=$(wc -c < "$1")
hdr_par=2
size=$((hdr_par * 16 + code_size))
code_par=$(((code_size + 15) / 16))

{
    printf 'MZ'
    word $((size % 512))            # bytes on the last page
    word $(((size + 511) / 512))    # pages
    word 0                          # relocations
    word $hdr_par                   # header size in paragraphs
    word $((0x10))                  # min. extra paragraphs (stack)
    word $((0xffff))                # max. extra paragraphs
    word $code_par                  # SS
    word $((0x100))                 # SP
    word 0                          # checksum
    word 0                          # IP
    word 0                          # CS
    word $((0x1c))                  # relocation table offset
    word 0                          # overlay
    printf '\0\0\0\0'               # pad the header to 32 bytes
    cat "$1"
} > "$2"
