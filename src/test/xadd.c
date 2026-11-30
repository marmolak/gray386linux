#include "emu_test.h"
#include <stdint.h>
#include <inttypes.h>

static uint32_t flags;
static uint32_t src;
static uint32_t dest;

#define TEST_DEFINE_XADD(W, LOCK_PREFIX, DEST, SRC) \
static void test_xadd_##W (void) {                  \
    __asm__ volatile (                              \
    LOCK_PREFIX " xaddl %1, %0\n\t"                 \
        "pushfl\n\t"                                \
        "popl %2\n\t"                               \
    : #DEST (dest), #SRC (src), "=m" (flags)        \
    : /* no input */                                \
    : "cc"                                          \
    );                                              \
}

#define TEST_CALL_XADD(W) do {                      \
        test_xadd_##W();                            \
    } while(0)

#define TEST_CHECK_RESULTS_XADD(W, DEST_VAL, SRC_VAL, ZF) do {              \
    printf(# W " a flags: 0x%" PRIx32 "\n", flags);                         \
    printf(# W " a dest: %" PRIu32 "\n", dest);                             \
    printf(# W " a src: %" PRIu32 "\n", src);                               \
    CHECK(# W " dest and src", dest == (DEST_VAL) && src == (SRC_VAL));     \
    CHECK(# W " zero flag", ((flags >> 6) & 1) == (ZF));                    \
} while(0)

TEST_DEFINE_XADD(regreg, "", +r, +r)
TEST_DEFINE_XADD(memreg, "", +m, +r)
TEST_DEFINE_XADD(lockmemreg, "lock", +m, +r)

static void preset_test_values_to_zero(void)
{
    flags = 0;
    src = 0;
    dest = 0;
}

static void preset_test_values(void)
{
    flags = UINT32_MAX;
    src = 666;
    dest = 111;
}

/*
 * Addressing forms, flags and operand sizes. Fixed registers, so the
 * asm can use any of them: ecx = source, esi = pointer, edi = index,
 * ebx = register destination / stack slot value, edx = flags.
 */
#define TARGET          16
#define GUARD           0x5a5a5a5aUL
uint32_t xa_mem[64];

struct xa_res {
    unsigned long src;
    unsigned long flags;
    unsigned long other;
};

#define XA_FUNC(NAME, PRE, INSN, POST)                                      \
static struct xa_res NAME(unsigned long src, void *p, unsigned long i,      \
                          unsigned long other)                              \
{                                                                           \
    unsigned long fl;                                                       \
                                                                            \
    __asm__ volatile (                                                      \
        PRE                                                                 \
        INSN "\n\t"                                                         \
        "pushfl\n\t"                                                        \
        "popl %%edx\n\t"                                                    \
        POST                                                                \
        : "+c" (src), "=d" (fl), "+b" (other)                               \
        : "S" (p), "D" (i)                                                  \
        : "memory", "cc");                                                  \
    return (struct xa_res){ src, fl, other };                               \
}

XA_FUNC(xa_abs, "", "lock xaddl %%ecx, xa_mem+64", "")
XA_FUNC(xa_reg, "", "lock xaddl %%ecx, (%%esi)", "")
XA_FUNC(xa_disp8neg, "", "lock xaddl %%ecx, -8(%%esi)", "")
XA_FUNC(xa_disp32, "", "lock xaddl %%ecx, 0x100(%%esi)", "")
XA_FUNC(xa_sib, "", "lock xaddl %%ecx, (%%esi,%%edi,4)", "")
XA_FUNC(xa_sibnobase, "", "lock xaddl %%ecx, xa_mem(,%%edi,4)", "")
XA_FUNC(xa_ebpneg, "pushl %%ebp\n\tmovl %%esi, %%ebp\n\t",
        "lock xaddl %%ecx, -4(%%ebp)", "popl %%ebp\n\t")
XA_FUNC(xa_esp, "pushl %%ebx\n\t",
        "lock xaddl %%ecx, (%%esp)", "popl %%ebx\n\t")
XA_FUNC(xa_regreg, "", "xaddl %%ecx, %%ebx", "")
XA_FUNC(xa_same, "", "xaddl %%ecx, %%ecx", "")
XA_FUNC(xa_byte, "", "lock xaddb %%cl, 1(%%esi)", "")
XA_FUNC(xa_bytehigh, "", "xaddb %%ch, %%bh", "")
XA_FUNC(xa_word, "", "lock xaddw %%cx, 2(%%esi)", "")

typedef struct xa_res (*xa_fn)(unsigned long, void *, unsigned long,
                               unsigned long);

static void xa_reset(uint32_t target)
{
    int i;

    for (i = 0; i < 64; i++)
        xa_mem[i] = GUARD;
    xa_mem[TARGET] = target;
}

static bool xa_guards_ok(void)
{
    int i;

    for (i = 0; i < 64; i++)
        if (i != TARGET && xa_mem[i] != GUARD)
            return false;
    return true;
}

static void test_mem_forms(void)
{
    char *target = (char *)&xa_mem[TARGET];
    const struct {
        const char *name;
        xa_fn fn;
        void *p;
        unsigned long i;
    } forms[] = {
        { "absolute", xa_abs, NULL, 0 },
        { "(%esi)", xa_reg, target, 0 },
        { "-8(%esi)", xa_disp8neg, target + 8, 0 },
        { "0x100(%esi)", xa_disp32, target - 0x100, 0 },
        { "(%esi,%edi,4)", xa_sib, xa_mem, TARGET },
        { "xa_mem(,%edi,4)", xa_sibnobase, NULL, TARGET },
        { "-4(%ebp)", xa_ebpneg, target + 4, 0 },
    };
    struct xa_res r;
    char name[128];
    unsigned int i;

    for (i = 0; i < sizeof(forms) / sizeof(forms[0]); i++) {
        xa_reset(1000);
        r = forms[i].fn(234, forms[i].p, forms[i].i, 0);
        snprintf(name, sizeof(name), "%s: sum stored", forms[i].name);
        CHECK_EQ(name, xa_mem[TARGET], 1234);
        snprintf(name, sizeof(name), "%s: old value returned",
                 forms[i].name);
        CHECK_EQ(name, r.src, 1000);
        snprintf(name, sizeof(name), "%s: touches only target",
                 forms[i].name);
        CHECK(name, xa_guards_ok());
    }

    r = xa_esp(234, NULL, 0, 1000);
    CHECK_EQ("(%esp): sum stored", r.other, 1234);
    CHECK_EQ("(%esp): old value returned", r.src, 1000);
}

static void test_reg_forms(void)
{
    struct xa_res r;

    r = xa_regreg(5, NULL, 0, 7);
    CHECK_EQ("%ecx,%ebx: sum in dest", r.other, 12);
    CHECK_EQ("%ecx,%ebx: old dest in src", r.src, 7);

    /* Source and destination are the same register: the sum wins. */
    r = xa_same(21, NULL, 0, 0);
    CHECK_EQ("%ecx,%ecx: sum", r.src, 42);
}

static void test_flags(void)
{
    struct xa_res r;

    xa_reset(0xffffffff);
    r = xa_reg(1, &xa_mem[TARGET], 0, 0);
    CHECK_EQ("flags 0xffffffff + 1", r.flags & FL_ARITH,
             FL_CF | FL_ZF | FL_PF | FL_AF);

    xa_reset(0x7fffffff);
    r = xa_reg(1, &xa_mem[TARGET], 0, 0);
    CHECK_EQ("flags 0x7fffffff + 1", r.flags & FL_ARITH,
             FL_OF | FL_SF | FL_PF | FL_AF);

    xa_reset(1);
    r = xa_reg(2, &xa_mem[TARGET], 0, 0);
    CHECK_EQ("flags 1 + 2", r.flags & FL_ARITH, FL_PF);
}

static void test_sizes(void)
{
    struct xa_res r;

    /* Byte at offset 1: 0x22 + 0xf0 = 0x112, carry out of the byte. */
    xa_reset(0x44332211);
    r = xa_byte(0xaabbccf0, &xa_mem[TARGET], 0, 0);
    CHECK_EQ("byte: stores one byte", xa_mem[TARGET], 0x44331211);
    CHECK_EQ("byte: old value in cl only", r.src, 0xaabbcc22);
    CHECK("byte: carry", r.flags & FL_CF);

    /* xaddb %ch, %bh */
    r = xa_bytehigh(0x0300, NULL, 0, 0xaa04bb);
    CHECK_EQ("byte %ch,%bh: sum in bh", r.other, 0xaa07bb);
    CHECK_EQ("byte %ch,%bh: old bh in ch", r.src, 0x0400);

    /* Word at offset 2. */
    xa_reset(0x44332211);
    r = xa_word(0xffff0001, &xa_mem[TARGET], 0, 0);
    CHECK_EQ("word: stores one word", xa_mem[TARGET], 0x44342211);
    CHECK_EQ("word: old value in cx only", r.src, 0xffff4433);
}

/* lock with a register destination raises #UD. */
static void lock_on_register(void *arg)
{
    (void) arg;
    /* lock xadd %ecx, %ebx */
    __asm__ volatile (".byte 0xf0, 0x0f, 0xc1, 0xcb" ::: "ecx", "ebx", "cc");
}

int main(int argc, char **argv)
{

    (void) argc;
    (void) argv;

    preset_test_values();
    TEST_CALL_XADD(regreg);
    TEST_CHECK_RESULTS_XADD(regreg, 777, 111, 0);

    preset_test_values_to_zero();
    TEST_CALL_XADD(regreg);
    TEST_CHECK_RESULTS_XADD(regreg, 0, 0, 1);

    preset_test_values();
    TEST_CALL_XADD(memreg);
    TEST_CHECK_RESULTS_XADD(memreg, 777, 111, 0);

    preset_test_values_to_zero();
    TEST_CALL_XADD(memreg);
    TEST_CHECK_RESULTS_XADD(memreg, 0, 0, 1);

    /*
     * LOCK PREFIX
     */
    preset_test_values();
    TEST_CALL_XADD(lockmemreg);
    TEST_CHECK_RESULTS_XADD(lockmemreg, 777, 111, 0);

    preset_test_values_to_zero();
    TEST_CALL_XADD(lockmemreg);
    TEST_CHECK_RESULTS_XADD(lockmemreg, 0, 0, 1);

    test_mem_forms();
    test_reg_forms();
    test_flags();
    test_sizes();
    CHECK_EQ("lock on register: SIGILL",
             emu_catch(lock_on_register, NULL, NULL), SIGILL);

    return emu_test_done("xadd");
}
