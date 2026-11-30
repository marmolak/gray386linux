/*
 * cmpxchg: all addressing forms, flags, operand sizes.
 *
 * The forms matter for the emulator, which decodes ModRM/SIB itself:
 * (%reg), negative disp8, disp32, SIB, (%esp), (%ebp), absolute.
 */
#include "emu_test.h"
#include <stdint.h>

/* Target of the memory forms is cx_mem[16]; its neighbours are guards. */
#define TARGET          16
#define GUARD           0x5a5a5a5aUL
uint32_t cx_mem[64];

struct cx_res {
    unsigned long acc;
    unsigned long flags;
    unsigned long other;    /* ebx: dest register or stack slot */
};

/*
 * Fixed registers, so the asm can use any of them in addressing:
 * eax = accumulator, ecx = new value, esi = pointer, edi = index,
 * ebx = register destination / stack slot value, edx = flags.
 */
#define CX_FUNC(NAME, PRE, INSN, POST)                                      \
static struct cx_res NAME(unsigned long acc, unsigned long nv, void *p,     \
                          unsigned long i, unsigned long other)             \
{                                                                           \
    unsigned long fl;                                                       \
                                                                            \
    __asm__ volatile (                                                      \
        PRE                                                                 \
        INSN "\n\t"                                                         \
        "pushfl\n\t"                                                        \
        "popl %%edx\n\t"                                                    \
        POST                                                                \
        : "+a" (acc), "=d" (fl), "+b" (other)                               \
        : "c" (nv), "S" (p), "D" (i)                                        \
        : "memory", "cc");                                                  \
    return (struct cx_res){ acc, fl, other };                               \
}

/* Memory forms, all addressing cx_mem[TARGET]. */
CX_FUNC(cx_abs, "", "lock cmpxchgl %%ecx, cx_mem+64", "")
CX_FUNC(cx_reg, "", "lock cmpxchgl %%ecx, (%%esi)", "")
CX_FUNC(cx_disp8, "", "lock cmpxchgl %%ecx, 8(%%esi)", "")
CX_FUNC(cx_disp8neg, "", "lock cmpxchgl %%ecx, -8(%%esi)", "")
CX_FUNC(cx_disp32, "", "lock cmpxchgl %%ecx, 0x100(%%esi)", "")
CX_FUNC(cx_sib, "", "lock cmpxchgl %%ecx, (%%esi,%%edi,4)", "")
CX_FUNC(cx_sib8, "", "lock cmpxchgl %%ecx, -0x40(%%esi,%%edi,8)", "")
CX_FUNC(cx_sibnobase, "", "lock cmpxchgl %%ecx, cx_mem(,%%edi,4)", "")
CX_FUNC(cx_nolock, "", "cmpxchgl %%ecx, (%%esi)", "")
CX_FUNC(cx_ebp, "pushl %%ebp\n\tmovl %%esi, %%ebp\n\t",
        "lock cmpxchgl %%ecx, (%%ebp)", "popl %%ebp\n\t")
CX_FUNC(cx_ebpneg, "pushl %%ebp\n\tmovl %%esi, %%ebp\n\t",
        "lock cmpxchgl %%ecx, -4(%%ebp)", "popl %%ebp\n\t")

/* Stack forms: the destination is a stack slot holding "other". */
CX_FUNC(cx_esp, "pushl %%ebx\n\t",
        "lock cmpxchgl %%ecx, (%%esp)", "popl %%ebx\n\t")
CX_FUNC(cx_esp8, "pushl %%ebx\n\tleal -8(%%esp), %%esp\n\t",
        "lock cmpxchgl %%ecx, 8(%%esp)", "leal 8(%%esp), %%esp\n\tpopl %%ebx\n\t")

/* Register forms: the destination is ebx ("other") or eax. */
CX_FUNC(cx_regreg, "", "cmpxchgl %%ecx, %%ebx", "")
CX_FUNC(cx_regacc, "", "cmpxchgl %%ecx, %%eax", "")

/* 8 and 16-bit forms. */
CX_FUNC(cx_byte, "", "lock cmpxchgb %%cl, 1(%%esi)", "")
CX_FUNC(cx_bytehigh, "", "lock cmpxchgb %%ch, 2(%%esi)", "")
CX_FUNC(cx_byteregs, "", "cmpxchgb %%ch, %%bh", "")
CX_FUNC(cx_word, "", "lock cmpxchgw %%cx, 2(%%esi)", "")
CX_FUNC(cx_wordreg, "", "cmpxchgw %%cx, %%bx", "")

typedef struct cx_res (*cx_fn)(unsigned long, unsigned long, void *,
                               unsigned long, unsigned long);

struct mem_form {
    const char *name;
    cx_fn fn;
    void *p;
    unsigned long i;
};

static void reset_mem(uint32_t target)
{
    int i;

    for (i = 0; i < 64; i++)
        cx_mem[i] = GUARD;
    cx_mem[TARGET] = target;
}

static bool guards_ok(void)
{
    int i;

    for (i = 0; i < 64; i++)
        if (i != TARGET && cx_mem[i] != GUARD)
            return false;
    return true;
}

static void test_mem_form(const struct mem_form *f)
{
    char name[128];
    struct cx_res r;

    /* Equal: the new value is stored, ZF set. */
    reset_mem(0x11111111);
    r = f->fn(0x11111111, 0x22222222, f->p, f->i, 0);
    snprintf(name, sizeof(name), "%s: equal stores", f->name);
    CHECK_EQ(name, cx_mem[TARGET], 0x22222222);
    snprintf(name, sizeof(name), "%s: equal keeps acc", f->name);
    CHECK_EQ(name, r.acc, 0x11111111);
    snprintf(name, sizeof(name), "%s: equal sets ZF", f->name);
    CHECK(name, r.flags & FL_ZF);
    snprintf(name, sizeof(name), "%s: equal touches only target", f->name);
    CHECK(name, guards_ok());

    /* Not equal: memory kept, acc loaded, ZF clear. */
    reset_mem(0x33333333);
    r = f->fn(0x11111111, 0x22222222, f->p, f->i, 0);
    snprintf(name, sizeof(name), "%s: not equal keeps memory", f->name);
    CHECK_EQ(name, cx_mem[TARGET], 0x33333333);
    snprintf(name, sizeof(name), "%s: not equal loads acc", f->name);
    CHECK_EQ(name, r.acc, 0x33333333);
    snprintf(name, sizeof(name), "%s: not equal clears ZF", f->name);
    CHECK(name, !(r.flags & FL_ZF));
    snprintf(name, sizeof(name), "%s: not equal touches only target",
             f->name);
    CHECK(name, guards_ok());
}

static void test_mem_forms(void)
{
    char *target = (char *)&cx_mem[TARGET];
    const struct mem_form forms[] = {
        { "absolute", cx_abs, NULL, 0 },
        { "(%esi)", cx_reg, target, 0 },
        { "8(%esi)", cx_disp8, target - 8, 0 },
        { "-8(%esi)", cx_disp8neg, target + 8, 0 },
        { "0x100(%esi)", cx_disp32, target - 0x100, 0 },
        { "(%esi,%edi,4)", cx_sib, cx_mem, TARGET },
        { "-0x40(%esi,%edi,8)", cx_sib8, cx_mem, (TARGET * 4 + 0x40) / 8 },
        { "cx_mem(,%edi,4)", cx_sibnobase, NULL, TARGET },
        { "(%ebp)", cx_ebp, target, 0 },
        { "-4(%ebp)", cx_ebpneg, target + 4, 0 },
        { "no lock (%esi)", cx_nolock, target, 0 },
    };
    unsigned int i;

    for (i = 0; i < sizeof(forms) / sizeof(forms[0]); i++)
        test_mem_form(&forms[i]);
}

static void test_stack_forms(void)
{
    struct cx_res r;

    r = cx_esp(0x11111111, 0x22222222, NULL, 0, 0x11111111);
    CHECK_EQ("(%esp): equal stores", r.other, 0x22222222);
    CHECK("(%esp): equal sets ZF", r.flags & FL_ZF);
    r = cx_esp(0x11111111, 0x22222222, NULL, 0, 0x33333333);
    CHECK_EQ("(%esp): not equal keeps slot", r.other, 0x33333333);
    CHECK_EQ("(%esp): not equal loads acc", r.acc, 0x33333333);

    r = cx_esp8(0x11111111, 0x22222222, NULL, 0, 0x11111111);
    CHECK_EQ("8(%esp): equal stores", r.other, 0x22222222);
    r = cx_esp8(0x11111111, 0x22222222, NULL, 0, 0x33333333);
    CHECK_EQ("8(%esp): not equal loads acc", r.acc, 0x33333333);
}

static void test_reg_forms(void)
{
    struct cx_res r;

    r = cx_regreg(5, 7, NULL, 0, 5);
    CHECK_EQ("%ebx: equal stores", r.other, 7);
    CHECK("%ebx: equal sets ZF", r.flags & FL_ZF);
    r = cx_regreg(5, 7, NULL, 0, 6);
    CHECK_EQ("%ebx: not equal keeps dest", r.other, 6);
    CHECK_EQ("%ebx: not equal loads acc", r.acc, 6);

    /* Destination is the accumulator itself: always equal. */
    r = cx_regacc(5, 7, NULL, 0, 0);
    CHECK_EQ("%eax: stores into acc", r.acc, 7);
    CHECK("%eax: sets ZF", r.flags & FL_ZF);
}

/* Flags are those of "cmp dest, acc", i.e. of acc - dest. */
static void test_flags(void)
{
    struct cx_res r;

    /* 1 - 2 = 0xffffffff: borrow, negative, even parity, AF. */
    reset_mem(2);
    r = cx_reg(1, 0, &cx_mem[TARGET], 0, 0);
    CHECK_EQ("flags 1 - 2", r.flags & FL_ARITH, FL_CF | FL_SF | FL_PF | FL_AF);

    /* 0x80000000 - 1 = 0x7fffffff: signed overflow. */
    reset_mem(1);
    r = cx_reg(0x80000000, 0, &cx_mem[TARGET], 0, 0);
    CHECK_EQ("flags 0x80000000 - 1", r.flags & FL_ARITH,
             FL_OF | FL_PF | FL_AF);

    /* 3 - 1 = 2: nothing but odd parity. */
    reset_mem(1);
    r = cx_reg(3, 0, &cx_mem[TARGET], 0, 0);
    CHECK_EQ("flags 3 - 1", r.flags & FL_ARITH, 0);

    /* Equal. */
    reset_mem(5);
    r = cx_reg(5, 9, &cx_mem[TARGET], 0, 0);
    CHECK_EQ("flags 5 - 5", r.flags & FL_ARITH, FL_ZF | FL_PF);
}

static void test_sizes(void)
{
    struct cx_res r;

    /* Byte at offset 1 of the target; the rest must stay. */
    reset_mem(0x44332211);
    r = cx_byte(0xaabbcc22, 0x99, &cx_mem[TARGET], 0, 0);
    CHECK_EQ("byte: equal stores one byte", cx_mem[TARGET], 0x44339911);
    CHECK("byte: equal sets ZF", r.flags & FL_ZF);
    CHECK_EQ("byte: equal keeps eax", r.acc, 0xaabbcc22);

    reset_mem(0x44332211);
    r = cx_byte(0xaabbcc77, 0x99, &cx_mem[TARGET], 0, 0);
    CHECK_EQ("byte: not equal keeps memory", cx_mem[TARGET], 0x44332211);
    CHECK_EQ("byte: not equal loads al only", r.acc, 0xaabbcc22);
    CHECK("byte: not equal clears ZF", !(r.flags & FL_ZF));

    /* %ch as the source. */
    reset_mem(0x44332211);
    r = cx_bytehigh(0x33, 0x9900, &cx_mem[TARGET], 0, 0);
    CHECK_EQ("byte %ch: stores ch", cx_mem[TARGET], 0x44992211);

    /* cmpxchgb %ch, %bh */
    r = cx_byteregs(0x12, 0x3400, NULL, 0, 0xaa12bb);
    CHECK_EQ("byte %ch,%bh: equal stores into bh", r.other, 0xaa34bb);
    r = cx_byteregs(0x12, 0x3400, NULL, 0, 0xaa56bb);
    CHECK_EQ("byte %ch,%bh: not equal loads al", r.acc, 0x56);

    /* Word at offset 2. */
    reset_mem(0x44332211);
    r = cx_word(0xaaaa4433, 0x7788, &cx_mem[TARGET], 0, 0);
    CHECK_EQ("word: equal stores", cx_mem[TARGET], 0x77882211);
    reset_mem(0x44332211);
    r = cx_word(0xaaaa1234, 0x7788, &cx_mem[TARGET], 0, 0);
    CHECK_EQ("word: not equal loads ax only", r.acc, 0xaaaa4433);

    r = cx_wordreg(0xffff1234, 0xbeef, NULL, 0, 0x55551234);
    CHECK_EQ("word %cx,%bx: equal stores bx only", r.other, 0x5555beef);
}

/* lock with a register destination raises #UD. */
static void lock_on_register(void *arg)
{
    (void) arg;
    /* lock cmpxchg %ecx, %ebx */
    __asm__ volatile (".byte 0xf0, 0x0f, 0xb1, 0xcb" ::: "eax", "ebx", "cc");
}

int main(int argc, char **argv)
{
    (void) argc;
    (void) argv;

    test_mem_forms();
    test_stack_forms();
    test_reg_forms();
    test_flags();
    test_sizes();
    CHECK_EQ("lock on register: SIGILL", emu_catch(lock_on_register, NULL,
                                                   NULL), SIGILL);

    return emu_test_done("cmpxchg");
}
