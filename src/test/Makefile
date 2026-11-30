# Tests of the i486 instruction emulator (arch/x86/kernel/i486_emu*.c).
#
# The emulator only runs on a CPU without these instructions: a real
# i386, or e.g. Bochs built with --enable-cpu-level=3. On anything newer
# (including QEMU) the tests run natively, which checks the tests
# themselves but not the emulator. See README.md.

CC = ../gray386/bin/musl-gcc
CFLAGS := -Wall -static -m32 -march=i386 -mtune=i386 -fno-stack-protector \
	-fomit-frame-pointer -mno-mmx -mno-sse -fno-pic -std=gnu11 -ggdb3

TESTS = cmpxchg xadd endbr32 bswap memsafe hintnop singlestep kmsg

STRIP ?= strip

# "make testbuild" in src/ installs the tests here and adds this
# directory to the initramfs of the test image only. Never install them
# into gray386/_install: that is the release image.
INSTALL_DIR = ../gray386/_test/test

.PHONY: all check install clean

all: $(TESTS)

%: %.c emu_test.h
	$(CC) $(CFLAGS) -o $@ $<

check: all
	./run_all.sh $(TESTS)

install: all
	mkdir -p $(INSTALL_DIR)
	cp $(TESTS) run_all.sh $(INSTALL_DIR)/
	$(STRIP) -s $(addprefix $(INSTALL_DIR)/,$(TESTS))

clean:
	rm -f $(TESTS)
