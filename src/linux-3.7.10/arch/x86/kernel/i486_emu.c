/*
 * Emulation of i486 instructions for user space on an i386.
 *
 * The i386 raises #UD for cmpxchg, xadd and bswap, which current
 * compilers and C libraries use freely, and for endbr32, which CET
 * enabled toolchains put at every indirect branch target.
 * do_invalid_op() hands such traps from flat 32-bit user mode to
 * i486_emu_handle(), which decodes the instruction and emulates it.
 */
#include <linux/kernel.h>
#include <linux/sched.h>
#include <linux/mm.h>
#include <linux/signal.h>
#include <linux/stddef.h>
#include <linux/swab.h>
#include <linux/uaccess.h>
#include <asm/i486_emu.h>
#include <asm/processor-flags.h>
#include "i486_emu_insn.h"

/*
 * Atomicity of the emulated locked instructions relies on there being
 * only one CPU: nothing else can touch user memory while we hold it.
 */
#ifdef CONFIG_SMP
#error "i486 instruction emulation does not support SMP"
#endif

#define EMU_ARITH_FLAGS	(X86_EFLAGS_CF | X86_EFLAGS_PF | X86_EFLAGS_AF | \
			 X86_EFLAGS_ZF | X86_EFLAGS_SF | X86_EFLAGS_OF)

static const unsigned int emu_reg_offset[8] = {
	[I486_REG_AX] = offsetof(struct pt_regs, ax),
	[I486_REG_CX] = offsetof(struct pt_regs, cx),
	[I486_REG_DX] = offsetof(struct pt_regs, dx),
	[I486_REG_BX] = offsetof(struct pt_regs, bx),
	[I486_REG_SP] = offsetof(struct pt_regs, sp),
	[I486_REG_BP] = offsetof(struct pt_regs, bp),
	[I486_REG_SI] = offsetof(struct pt_regs, si),
	[I486_REG_DI] = offsetof(struct pt_regs, di),
};

static unsigned long *emu_reg32(struct pt_regs *regs, int reg)
{
	return (unsigned long *)((char *)regs + emu_reg_offset[reg]);
}

static unsigned long emu_get_reg(struct pt_regs *regs, int reg, int size)
{
	return *emu_reg32(regs, reg);
}

static void emu_set_reg(struct pt_regs *regs, int reg, int size,
			unsigned long val)
{
	*emu_reg32(regs, reg) = val;
}

static void emu_set_arith_flags(struct pt_regs *regs, unsigned long flags)
{
	regs->flags = (regs->flags & ~EMU_ARITH_FLAGS) |
		      (flags & EMU_ARITH_FLAGS);
}

/* *res = a + b, returns the resulting EFLAGS. */
static unsigned long emu_add(unsigned long a, unsigned long b,
			     unsigned long *res, int size)
{
	unsigned long flags;

	asm("addl %2, %0\n\t"
	    "pushfl\n\t"
	    "popl %1"
	    : "+r" (a), "=r" (flags)
	    : "r" (b)
	    : "cc");
	*res = a;
	return flags;
}

static unsigned long emu_ea(struct pt_regs *regs, const struct i486_insn *insn)
{
	unsigned long ea = (unsigned long)insn->disp;

	if (insn->base != I486_REG_NONE)
		ea += *emu_reg32(regs, insn->base);
	if (insn->index != I486_REG_NONE)
		ea += *emu_reg32(regs, insn->index) << insn->scale;
	return ea;
}

/* Raise SIGSEGV for addr like a page fault in user mode would. */
static void emu_sigsegv(unsigned long addr)
{
	struct mm_struct *mm = current->mm;
	struct vm_area_struct *vma;
	siginfo_t info;
	int code = SEGV_MAPERR;

	down_read(&mm->mmap_sem);
	vma = find_vma(mm, addr);
	if (vma && vma->vm_start <= addr)
		code = SEGV_ACCERR;
	up_read(&mm->mmap_sem);

	info.si_signo = SIGSEGV;
	info.si_errno = 0;
	info.si_code = code;
	info.si_addr = (void __user *)addr;
	force_sig_info(SIGSEGV, &info, current);
}

/* Fetch up to I486_INSN_MAX_LEN bytes at ip, returns how many we got. */
static int emu_fetch(unsigned long ip, unsigned char *buf)
{
	int n;

	for (n = 0; n < I486_INSN_MAX_LEN; n++)
		if (get_user(buf[n], (unsigned char __user *)(ip + n)))
			break;
	return n;
}

/*
 * Operation on the rm (destination) operand. Gets its value in *dest
 * and returns true when *dest is to be written back.
 */
typedef bool (*emu_op_t)(struct pt_regs *regs, const struct i486_insn *insn,
			 unsigned long *dest);

/*
 * Read-modify-write of the rm operand. Returns 0, or -EFAULT after
 * raising SIGSEGV.
 */
static int emu_rmw(struct pt_regs *regs, const struct i486_insn *insn,
		   emu_op_t op)
{
	unsigned long ea, val;

	if (!insn->is_mem) {
		val = emu_get_reg(regs, insn->rm, insn->size);
		if (op(regs, insn, &val))
			emu_set_reg(regs, insn->rm, insn->size, val);
		return 0;
	}

	ea = emu_ea(regs, insn);
	if (get_user(val, (unsigned long __user *)ea))
		goto fault;
	if (op(regs, insn, &val) && put_user(val, (unsigned long __user *)ea))
		goto fault;
	return 0;

fault:
	emu_sigsegv(ea);
	return -EFAULT;
}

/* cmpxchg r/m, r: if (acc == r/m) r/m = r, ZF = 1; else acc = r/m, ZF = 0 */
static bool emu_cmpxchg(struct pt_regs *regs, const struct i486_insn *insn,
			unsigned long *dest)
{
	unsigned long acc = emu_get_reg(regs, I486_REG_AX, insn->size);

	if (acc == *dest) {
		regs->flags |= X86_EFLAGS_ZF;
		*dest = emu_get_reg(regs, insn->reg, insn->size);
		return true;
	}

	regs->flags &= ~X86_EFLAGS_ZF;
	emu_set_reg(regs, I486_REG_AX, insn->size, *dest);
	return false;
}

/* xadd r/m, r: tmp = r + r/m; r = r/m; r/m = tmp */
static bool emu_xadd(struct pt_regs *regs, const struct i486_insn *insn,
		     unsigned long *dest)
{
	unsigned long src = emu_get_reg(regs, insn->reg, insn->size);
	unsigned long sum, flags;

	flags = emu_add(src, *dest, &sum, insn->size);
	emu_set_arith_flags(regs, flags);
	/* r is written first, so that xadd %reg, %reg leaves the sum. */
	emu_set_reg(regs, insn->reg, insn->size, *dest);
	*dest = sum;
	return true;
}

/*
 * Returns 1 when the trap was handled: the instruction was emulated or
 * a signal was raised for it. Returns 0 to let the caller raise SIGILL.
 */
int i486_emu_handle(struct pt_regs *regs)
{
	unsigned char buf[I486_INSN_MAX_LEN];
	struct i486_insn insn;
	struct pt_regs saved;
	unsigned long *reg;
	int avail, ret;

	avail = emu_fetch(regs->ip, buf);
	ret = i486_emu_decode(buf, avail, &insn);
	if (ret == -EFAULT) {
		emu_sigsegv(regs->ip + avail);
		return 1;
	}
	if (ret)
		return 0;

	/* Keep the registers intact when the instruction faults. */
	saved = *regs;

	switch (insn.op) {
	case I486_OP_NOP:
		break;

	case I486_OP_CMPXCHG:
		if (insn.prefixes & ~I486_PFX_LOCK)
			return 0;
		ret = emu_rmw(regs, &insn, emu_cmpxchg);
		break;

	case I486_OP_XADD:
		if (insn.prefixes & ~I486_PFX_LOCK)
			return 0;
		ret = emu_rmw(regs, &insn, emu_xadd);
		break;

	case I486_OP_BSWAP:
		if (insn.prefixes)
			return 0;
		reg = emu_reg32(regs, insn.reg);
		*reg = swab32(*reg);
		break;

	default:
		return 0;
	}

	if (ret) {
		*regs = saved;
		return 1;
	}

	regs->ip += insn.len;
	return 1;
}
