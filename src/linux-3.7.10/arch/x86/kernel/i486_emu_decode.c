/*
 * Instruction decoder for the i486 instruction emulator.
 *
 * A pure function over a byte buffer: it does not touch registers or
 * memory, so it can be unit tested in user space (src/test/decoder).
 */
#include <linux/types.h>
#include <linux/errno.h>
#include "i486_emu_insn.h"

struct i486_decoder {
	const unsigned char *buf;
	int avail;
	int pos;
};

static int next_byte(struct i486_decoder *d, unsigned char *b)
{
	/* Longer instructions raise #GP on real hardware. */
	if (d->pos >= I486_INSN_MAX_LEN)
		return -EOPNOTSUPP;
	if (d->pos >= d->avail)
		return -EFAULT;
	*b = d->buf[d->pos++];
	return 0;
}

/* Read a little endian, sign extended displacement of 1 or 4 bytes. */
static int next_disp(struct i486_decoder *d, int bytes, int *disp)
{
	unsigned int val = 0;
	unsigned char b;
	int i, ret;

	for (i = 0; i < bytes; i++) {
		ret = next_byte(d, &b);
		if (ret)
			return ret;
		val |= (unsigned int)b << (8 * i);
	}

	if (bytes == 1)
		*disp = (signed char)val;
	else
		*disp = (int)val;
	return 0;
}

/* 32-bit addressing ModRM, with optional SIB and displacement. */
static int decode_modrm(struct i486_decoder *d, struct i486_insn *insn)
{
	unsigned char modrm, sib;
	int ret;

	ret = next_byte(d, &modrm);
	if (ret)
		return ret;

	insn->mod = modrm >> 6;
	insn->reg = (modrm >> 3) & 7;
	insn->rm = modrm & 7;
	insn->base = I486_REG_NONE;
	insn->index = I486_REG_NONE;
	insn->scale = 0;
	insn->disp = 0;

	if (insn->mod == 3) {
		insn->is_mem = 0;
		return 0;
	}
	insn->is_mem = 1;

	if (insn->rm == 4) {
		ret = next_byte(d, &sib);
		if (ret)
			return ret;

		insn->scale = sib >> 6;
		/* Index 4 (esp) means no index. */
		if (((sib >> 3) & 7) != I486_REG_SP)
			insn->index = (sib >> 3) & 7;
		/* Base 5 (ebp) with mod 0 means disp32 and no base. */
		if ((sib & 7) == I486_REG_BP && insn->mod == 0)
			return next_disp(d, 4, &insn->disp);
		insn->base = sib & 7;
	} else if (insn->rm == 5 && insn->mod == 0) {
		/* Absolute disp32. */
		return next_disp(d, 4, &insn->disp);
	} else {
		insn->base = insn->rm;
	}

	if (insn->mod == 1)
		return next_disp(d, 1, &insn->disp);
	if (insn->mod == 2)
		return next_disp(d, 4, &insn->disp);
	return 0;
}

int i486_emu_decode(const unsigned char *buf, int avail,
		    struct i486_insn *insn)
{
	struct i486_decoder d = { .buf = buf, .avail = avail, .pos = 0 };
	struct i486_insn empty = { .op = I486_OP_NONE };
	unsigned char b;
	int ret;

	*insn = empty;

	for (;;) {
		ret = next_byte(&d, &b);
		if (ret)
			return ret;

		switch (b) {
		case 0xf0:
			insn->prefixes |= I486_PFX_LOCK;
			continue;
		case 0x66:
			insn->prefixes |= I486_PFX_OPSIZE;
			continue;
		case 0xf2:
			insn->prefixes |= I486_PFX_REPNE;
			continue;
		case 0xf3:
			insn->prefixes |= I486_PFX_REP;
			continue;
		case 0x26: case 0x2e: case 0x36: case 0x3e:
		case 0x64: case 0x65:
			insn->prefixes |= I486_PFX_SEG;
			insn->seg = b;
			continue;
		}
		break;
	}

	/* All emulated instructions are two byte opcodes. */
	if (b != 0x0f)
		return -EOPNOTSUPP;

	ret = next_byte(&d, &b);
	if (ret)
		return ret;
	insn->opcode = b;
	/* Byte forms ignore the operand size prefix. */
	insn->size = (insn->prefixes & I486_PFX_OPSIZE) ? 2 : 4;

	switch (b) {
	case 0xb0:
		insn->size = 1;
		/* fall through */
	case 0xb1:
		insn->op = I486_OP_CMPXCHG;
		ret = decode_modrm(&d, insn);
		break;

	case 0xc0:
		insn->size = 1;
		/* fall through */
	case 0xc1:
		insn->op = I486_OP_XADD;
		ret = decode_modrm(&d, insn);
		break;

	case 0xc8: case 0xc9: case 0xca: case 0xcb:
	case 0xcc: case 0xcd: case 0xce: case 0xcf:
		insn->op = I486_OP_BSWAP;
		insn->reg = b & 7;
		break;

	case 0x18: case 0x19: case 0x1a: case 0x1b:
	case 0x1c: case 0x1d: case 0x1e: case 0x1f:
		/*
		 * Hint NOPs (P6+): multi-byte nopl/nopw, prefetch, and the CET
		 * instructions that are NOPs without CET (endbr32, endbr64,
		 * rdssp). The ModRM operand is decoded for the length only,
		 * memory is not accessed.
		 */
		insn->op = I486_OP_NOP;
		ret = decode_modrm(&d, insn);
		break;

	default:
		return -EOPNOTSUPP;
	}

	if (ret)
		return ret;

	insn->len = d.pos;
	return 0;
}
