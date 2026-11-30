# Unit test of the i486 emulator's instruction decoder, run on the
# build host: the decoder is a pure function over a byte buffer.
#
#   make check          build and run
#   make check SAN=1    the same with address/undefined sanitizers

KERNEL_DIR = ../../linux-3.7.10/arch/x86/kernel

CC ?= cc
CFLAGS = -Wall -Wextra -Wno-unused-parameter -O1 -g -Ishim -I$(KERNEL_DIR)
ifeq ($(SAN),1)
CFLAGS += -fsanitize=address,undefined -fno-sanitize-recover=all
endif

.PHONY: all check clean

all: decoder_test

decoder_test: decoder_test.c $(KERNEL_DIR)/i486_emu_decode.c \
		$(KERNEL_DIR)/i486_emu_insn.h
	$(CC) $(CFLAGS) -o $@ decoder_test.c $(KERNEL_DIR)/i486_emu_decode.c

check: decoder_test
	./decoder_test

clean:
	rm -f decoder_test
