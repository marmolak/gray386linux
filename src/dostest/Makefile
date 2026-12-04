# Small DOS test programs for emu2 / emu2-vm86.
#
#  BENCH.COM [n]  CPU loop timed with the BIOS tick counter
#  VIDEO.COM      direct write to the text video memory, INT 16h
#  CPU386.COM     32-bit registers (386+)
#  HELLO.EXE      MZ executable
#  VGA13.COM      mode 13h on the real VGA card (EMU2_VGA=1, console)
#  KEYS.COM       own INT 9 handler, scan codes with presses and releases
#  PIT.COM        IRQ 0 rate measured for several PIT channel 0 rates

PROGS = BENCH.COM VIDEO.COM CPU386.COM HELLO.EXE VGA13.COM KEYS.COM PIT.COM

.PHONY: all clean
all: $(PROGS)

%.o: %.S print.inc
	as --32 -o $@ $<

COM_LD = ld -m elf_i386 -Ttext 0x100 -e _start --oformat binary

BENCH.COM: bench.o
	$(COM_LD) -o $@ $<

VIDEO.COM: video.o
	$(COM_LD) -o $@ $<

CPU386.COM: cpu386.o
	$(COM_LD) -o $@ $<

VGA13.COM: vga13.o
	$(COM_LD) -o $@ $<

KEYS.COM: keys.o
	$(COM_LD) -o $@ $<

PIT.COM: pit.o
	$(COM_LD) -o $@ $<

hello.bin: hello.o
	ld -m elf_i386 -Ttext 0 -e _start --oformat binary -o $@ $<

HELLO.EXE: hello.bin mkexe.sh
	./mkexe.sh hello.bin $@

clean:
	rm -f *.o hello.bin $(PROGS)
