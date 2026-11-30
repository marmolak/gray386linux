/*
 * Decoded instruction for the i486 instruction emulator.
 *
 * Shared by the decoder (i486_emu_decode.c), the executor (i486_emu.c)
 * and the user space unit test of the decoder (src/test/decoder).
 */
#ifndef _X86_KERNEL_I486_EMU_INSN_H
#define _X86_KERNEL_I486_EMU_INSN_H

#define I486_INSN_MAX_LEN	15

/* Instructions the emulator knows. */
enum i486_op {
	I486_OP_NONE = 0,
	I486_OP_CMPXCHG,	/* 0f b0 /r, 0f b1 /r */
	I486_OP_XADD,		/* 0f c0 /r, 0f c1 /r */
	I486_OP_BSWAP,		/* 0f c8+r */
	I486_OP_NOP,		/* hint NOPs: 0f 18 /r .. 0f 1f /r */
};

/* Prefixes seen in front of the opcode. */
#define I486_PFX_LOCK		0x01	/* f0 */
#define I486_PFX_OPSIZE		0x02	/* 66 */
#define I486_PFX_REPNE		0x04	/* f2 */
#define I486_PFX_REP		0x08	/* f3 */
#define I486_PFX_SEG		0x10	/* 26, 2e, 36, 3e, 64, 65 */

/* General purpose registers in ModRM/SIB/opcode encoding order. */
#define I486_REG_AX		0
#define I486_REG_CX		1
#define I486_REG_DX		2
#define I486_REG_BX		3
#define I486_REG_SP		4
#define I486_REG_BP		5
#define I486_REG_SI		6
#define I486_REG_DI		7
#define I486_REG_NONE		(-1)

struct i486_insn {
	int op;			/* enum i486_op */
	int len;		/* total length in bytes, prefixes included */
	unsigned int prefixes;	/* I486_PFX_* */
	unsigned char seg;	/* segment override prefix byte, if any */
	unsigned char opcode;	/* opcode byte following 0x0f */
	unsigned char size;	/* operand size in bytes: 1, 2 or 4 */

	/*
	 * ModRM. For bswap, reg is the register encoded in the opcode.
	 * The rm operand is a register when !is_mem, otherwise it is
	 * memory at: base + (index << scale) + disp.
	 */
	unsigned char mod;
	unsigned char reg;
	unsigned char rm;
	int is_mem;
	int base;		/* I486_REG_* or I486_REG_NONE */
	int index;		/* I486_REG_* or I486_REG_NONE */
	unsigned char scale;	/* shift: 0..3 */
	int disp;		/* sign extended displacement */
};

/*
 * Decode the instruction in buf, of which avail bytes could be fetched.
 *
 * Returns 0 on success, -EFAULT if the instruction is longer than the
 * avail bytes (the next byte could not be fetched) and -EOPNOTSUPP if
 * the instruction is not one the emulator knows.
 */
int i486_emu_decode(const unsigned char *buf, int avail,
		    struct i486_insn *insn);

#endif /* _X86_KERNEL_I486_EMU_INSN_H */
