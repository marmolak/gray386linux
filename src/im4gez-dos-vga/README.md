# im4gez, DOS VGA version

Test program for the VGA passthrough of emu2-vm86 (`EMU2_VGA=1`): sets
mode 13h through the video BIOS, programs the palette through the DAC
ports and reads `image.raw` (320x200, 256 colors) straight into the video
memory at A000:0000. A key returns to text mode.

From https://github.com/marmolak/im4gez, directory `dos-vga`, commit
e384e356799baa4bf26e799b5c55039e20839cc4, MIT license (`LICENSE`).
`MAIN.EXE` is the prebuilt binary from `dos-vga/bin`, built with Open
Watcom 1.9 (`compile.bat`), which we don't have in the build
environment; `MAIN.CPP` is its source.

Built only by `make testbuild`, installed into `/dos/im4gez`. The
program opens `image.raw` from the current directory:

    cd /dos/im4gez && ./MAIN.EXE

On the text console `dosrun` turns on `EMU2_VGA=1` by itself; in tmux,
ssh or on a serial line it can't run.
