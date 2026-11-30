/*
 * Emulation of i486 instructions for user space on an i386.
 *
 * The i386 raises #UD for cmpxchg, xadd and bswap, which current
 * compilers and C libraries use freely, and for the hint NOPs, such as
 * the endbr32 CET enabled toolchains put at every indirect branch
 * target, or the multi-byte nopl used for code alignment.
 * do_invalid_op() hands such traps from flat 32-bit user mode to
 * i486_emu_handle(), which decodes the instruction and emulates it.
 */
#include <linux/highmem.h>
#include <linux/kernel.h>
#include <linux/sched.h>
#include <linux/mm.h>
#include <linux/signal.h>
#include <linux/stddef.h>
#include <linux/string.h>
#include <linux/swab.h>
#include <linux/uaccess.h>
#include <asm/debugreg.h>
#include <asm/i486_emu.h>
#include <asm/processor-flags.h>
#include <asm/ptrace.h>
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

static unsigned long emu_size_mask(int size)
{
	return size == 4 ? ~0UL : (1UL << (8 * size)) - 1;
}

/*
 * Register access by operand size. Byte registers 0-3 are al, cl, dl,
 * bl, and 4-7 are ah, ch, dh, bh: bits 8-15 of eax, ecx, edx, ebx.
 */
static unsigned long emu_get_reg(struct pt_regs *regs, int reg, int size)
{
	if (size == 1 && reg >= 4)
		return (*emu_reg32(regs, reg - 4) >> 8) & 0xff;
	return *emu_reg32(regs, reg) & emu_size_mask(size);
}

static void emu_set_reg(struct pt_regs *regs, int reg, int size,
			unsigned long val)
{
	unsigned long mask = emu_size_mask(size);
	unsigned long *r;

	val &= mask;
	if (size == 1 && reg >= 4) {
		r = emu_reg32(regs, reg - 4);
		*r = (*r & ~(mask << 8)) | (val << 8);
		return;
	}
	r = emu_reg32(regs, reg);
	*r = (*r & ~mask) | val;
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

	switch (size) {
	case 1:
		asm("addb %b2, %b0\n\t"
		    "pushfl\n\t"
		    "popl %1"
		    : "+q" (a), "=r" (flags)
		    : "q" (b)
		    : "cc");
		break;
	case 2:
		asm("addw %w2, %w0\n\t"
		    "pushfl\n\t"
		    "popl %1"
		    : "+r" (a), "=r" (flags)
		    : "r" (b)
		    : "cc");
		break;
	default:
		asm("addl %2, %0\n\t"
		    "pushfl\n\t"
		    "popl %1"
		    : "+r" (a), "=r" (flags)
		    : "r" (b)
		    : "cc");
		break;
	}
	*res = a & emu_size_mask(size);
	return flags;
}

/* Returns the EFLAGS of a - b, as set by cmp. */
static unsigned long emu_cmp(unsigned long a, unsigned long b, int size)
{
	unsigned long flags;

	switch (size) {
	case 1:
		asm("cmpb %b2, %b1\n\t"
		    "pushfl\n\t"
		    "popl %0"
		    : "=r" (flags)
		    : "q" (a), "q" (b)
		    : "cc");
		break;
	case 2:
		asm("cmpw %w2, %w1\n\t"
		    "pushfl\n\t"
		    "popl %0"
		    : "=r" (flags)
		    : "r" (a), "r" (b)
		    : "cc");
		break;
	default:
		asm("cmpl %2, %1\n\t"
		    "pushfl\n\t"
		    "popl %0"
		    : "=r" (flags)
		    : "r" (a), "r" (b)
		    : "cc");
		break;
	}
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
 * Read-modify-write of an operand in user memory. The operand may
 * span two pages. Returns 0, or -EFAULT after raising SIGSEGV.
 */
static int emu_rmw_mem(struct pt_regs *regs, const struct i486_insn *insn,
		       emu_op_t op)
{
	struct mm_struct *mm = current->mm;
	unsigned long ea, fault_addr, val = 0;
	unsigned int off, len0, len1;
	struct page *pages[2];
	char *map[2];
	int npages, i, ret;
	bool write;

	ea = emu_ea(regs, insn);
	if (!access_ok(VERIFY_WRITE, (void __user *)ea, insn->size)) {
		emu_sigsegv(ea);
		return -EFAULT;
	}

	off = ea & ~PAGE_MASK;
	len0 = min_t(unsigned int, insn->size, PAGE_SIZE - off);
	len1 = insn->size - len0;
	npages = len1 ? 2 : 1;

	/*
	 * Pin the page(s) for writing. get_user_pages() with write set
	 * breaks copy-on-write and fails for mappings that are not
	 * writable. Writing through the user address would not be safe on
	 * an i386: without CR0.WP the CPU ignores page write protection in
	 * kernel mode, so we could write to a page shared with another
	 * process or to the page cache.
	 *
	 * mmap_sem is held until the write is done, so that no fork(),
	 * munmap() or mprotect() can change the mapping of the pinned
	 * pages meanwhile.
	 */
	down_read(&mm->mmap_sem);
	ret = get_user_pages(current, mm, ea & PAGE_MASK, npages, 1, 0, pages,
			     NULL);
	if (ret != npages) {
		for (i = 0; i < ret; i++)
			put_page(pages[i]);
		up_read(&mm->mmap_sem);
		/* The first page that could not be pinned. */
		fault_addr = ret > 0 ? (ea & PAGE_MASK) + PAGE_SIZE : ea;
		emu_sigsegv(fault_addr);
		return -EFAULT;
	}

	/*
	 * This is a uniprocessor and we do not sleep from here until
	 * preempt_enable(), and the access through the kernel mapping of
	 * the pinned pages cannot fault: nothing else can access the
	 * operand meanwhile, so the read-modify-write is atomic.
	 */
	preempt_disable();
	for (i = 0; i < npages; i++)
		map[i] = kmap_atomic(pages[i]);

	memcpy(&val, map[0] + off, len0);
	if (len1)
		memcpy((char *)&val + len0, map[1], len1);

	write = op(regs, insn, &val);
	if (write) {
		memcpy(map[0] + off, &val, len0);
		if (len1)
			memcpy(map[1], (char *)&val + len0, len1);
	}

	for (i = npages - 1; i >= 0; i--)
		kunmap_atomic(map[i]);
	preempt_enable();

	for (i = 0; i < npages; i++) {
		if (write)
			set_page_dirty_lock(pages[i]);
		put_page(pages[i]);
	}
	up_read(&mm->mmap_sem);
	return 0;
}

/*
 * Read-modify-write of the rm operand. Returns 0, or -EFAULT after
 * raising SIGSEGV.
 */
static int emu_rmw(struct pt_regs *regs, const struct i486_insn *insn,
		   emu_op_t op)
{
	unsigned long val;

	if (insn->is_mem)
		return emu_rmw_mem(regs, insn, op);

	val = emu_get_reg(regs, insn->rm, insn->size);
	if (op(regs, insn, &val))
		emu_set_reg(regs, insn->rm, insn->size, val);
	return 0;
}

/*
 * cmpxchg r/m, r: if (acc == r/m) r/m = r; else acc = r/m
 * Flags are set as by "cmp r/m, acc".
 */
static bool emu_cmpxchg(struct pt_regs *regs, const struct i486_insn *insn,
			unsigned long *dest)
{
	unsigned long acc = emu_get_reg(regs, I486_REG_AX, insn->size);
	unsigned long flags;

	flags = emu_cmp(acc, *dest, insn->size);
	emu_set_arith_flags(regs, flags);

	if (flags & X86_EFLAGS_ZF)
		*dest = emu_get_reg(regs, insn->reg, insn->size);
	else
		emu_set_reg(regs, I486_REG_AX, insn->size, *dest);

	/*
	 * The destination is always written, with its old value when the
	 * comparison fails, like the i486 does. So a read-only destination
	 * faults either way.
	 */
	return true;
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
		/* lock on a NOP raises #UD. */
		if (insn.prefixes & I486_PFX_LOCK)
			return 0;
		break;

	case I486_OP_CMPXCHG:
		if (insn.prefixes & ~(I486_PFX_LOCK | I486_PFX_OPSIZE))
			return 0;
		/* lock with a register operand raises #UD. */
		if ((insn.prefixes & I486_PFX_LOCK) && !insn.is_mem)
			return 0;
		ret = emu_rmw(regs, &insn, emu_cmpxchg);
		break;

	case I486_OP_XADD:
		if (insn.prefixes & ~(I486_PFX_LOCK | I486_PFX_OPSIZE))
			return 0;
		/* lock with a register operand raises #UD. */
		if ((insn.prefixes & I486_PFX_LOCK) && !insn.is_mem)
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

	/*
	 * With the trap flag set the CPU raises a single-step #DB after
	 * each instruction, which the #UD of this one prevented. Raise it
	 * here, so that a debugger single-stepping over an emulated
	 * instruction stops right after it.
	 */
	if (regs->flags & X86_EFLAGS_TF) {
		current->thread.debugreg6 |= DR_STEP;
		send_sigtrap(current, regs, 0, TRAP_TRACE);
	}
	return 1;
}
