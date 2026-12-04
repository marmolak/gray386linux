# Vlak (The Train) 1.00

DOS game by Miroslav Němeček, 1993: a snake-like game, collect all the
items and drive the train out through the gate, 50 scenes. Test program
for the VGA passthrough of emu2-vm86: EGA/VGA mode 0Dh (320x200, 16
colors) through the video BIOS, the map mask register at 3C4h and the
video memory at A000:0000, keys through INT 16h, timing from the BIOS
tick counter at 0:046Ch. The PC speaker sound (ports 42h, 43h, 61h) is
not played by emu2, the game runs silent.

`VLAK.COM` (13154 bytes) is the original release, unmodified, from
`Vlak100.zip` at https://breatharian.eu/sw/vlak/index.html, identical to
https://github.com/Panda381/DOS-Progs/tree/main/HRY/VLAK/V100 (source
`SOURCE/VLAK.ASM` there):

    sha256 3ffe067e5d17f8184fde435a0be23af3f56df8ce6ef5e23bcd3f74344b87b48d

It is compressed by PROCOMP and guarded by POJ, both by the same author.
POJ checks the checksum and the size of the file at start and stops with
"Program POSKOZEN !" when the file is changed, so keep it as it is.

License, from the author's page (Czech original and translation):

> Licence: Hra je plně freeware a open source - kterékoliv podklady zde
> uvedené (grafika, zvuky, zdrojové kódy) můžete volně používat k
> jakýmkoliv účelům, včetně komerčních.

> License: The game is fully freeware and open source - any materials
> given here (graphics, sounds, source code) may be used freely for any
> purpose, including commercial.

Built only by `make testbuild`, installed into `/dos/vlak`. On the text
console (tty1...), as root:

    /dos/vlak/VLAK.COM

`dosrun` turns on `EMU2_VGA=1` by itself there; in tmux, ssh or on a
serial line it can't run.
