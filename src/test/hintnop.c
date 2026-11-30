/*
 * Hint NOPs (0f 18 /r .. 0f 1f /r): NOPs on the P6 and later, #UD on
 * the i386 and i486. The emulator skips them without touching memory,
 * so their memory operands point to an unmapped address here.
 */
#include "emu_test.h"

#define BAD_ADDR    0x00001000UL

/* All arithmetic flags set, and the always set bit 1. */
#define KNOWN_FLAGS (FL_ARITH | 0x2)

struct regs {
    unsigned long eax, ecx, edx, esi, edi, flags;
};

#define HINT_FUNC(NAME, INSN)                                               \
static void hint_##NAME(struct regs *r)                                     \
{                                                                           \
    __asm__ volatile (                                                      \
        "pushl %6\n\t"                                                      \
        "popfl\n\t"                                                         \
        INSN "\n\t"                                                         \
        "pushfl\n\t"                                                        \
        "popl %5\n\t"                                                       \
        : "+a" (r->eax), "+c" (r->ecx), "+d" (r->edx), "+S" (r->esi),       \
          "+D" (r->edi), "=m" (r->flags)                                    \
        : "i" (KNOWN_FLAGS)                                                 \
        : "memory", "cc");                                                  \
}

HINT_FUNC(endbr32, "endbr32")
HINT_FUNC(endbr64, "endbr64")
HINT_FUNC(nopl, "nopl (%%eax)")
HINT_FUNC(nopl_disp8, "nopl 0x7f(%%eax)")
HINT_FUNC(nopl_sib, "nopl 0x0(%%eax,%%ecx,4)")
HINT_FUNC(nopw_sib, "nopw 0x0(%%eax,%%eax,1)")
HINT_FUNC(nopw_cs, "nopw %%cs:0x0(%%eax,%%eax,1)")
HINT_FUNC(nopl_disp32, "nopl 0x12345678(%%eax)")
HINT_FUNC(nopl_reg, "nopl %%esi")
HINT_FUNC(prefetchnta, "prefetchnta (%%eax)")
HINT_FUNC(rdsspd, "rdsspd %%edi")

static void check_hint(const char *name, void (*fn)(struct regs *))
{
    struct regs before = { BAD_ADDR, 3, 0x1234, 0x5678, 0x9abc, 0 };
    struct regs after = before;
    char buf[128];

    fn(&after);

    snprintf(buf, sizeof(buf), "%s: registers kept", name);
    CHECK(buf, after.eax == before.eax && after.ecx == before.ecx &&
          after.edx == before.edx && after.esi == before.esi &&
          after.edi == before.edi);
    snprintf(buf, sizeof(buf), "%s: flags kept", name);
    CHECK_EQ(buf, after.flags & FL_ARITH, FL_ARITH);
}

/* lock on a hint NOP raises #UD. */
static void lock_nop(void *arg)
{
    (void) arg;
    /* lock nopl (%eax) */
    __asm__ volatile (".byte 0xf0, 0x0f, 0x1f, 0x00" : : "a" (BAD_ADDR));
}

int main(int argc, char **argv)
{
    (void) argc;
    (void) argv;

    check_hint("endbr32", hint_endbr32);
    check_hint("endbr64", hint_endbr64);
    check_hint("nopl (%eax)", hint_nopl);
    check_hint("nopl 0x7f(%eax)", hint_nopl_disp8);
    check_hint("nopl 0x0(%eax,%ecx,4)", hint_nopl_sib);
    check_hint("nopw 0x0(%eax,%eax,1)", hint_nopw_sib);
    check_hint("nopw %cs:0x0(%eax,%eax,1)", hint_nopw_cs);
    check_hint("nopl 0x12345678(%eax)", hint_nopl_disp32);
    check_hint("nopl %esi", hint_nopl_reg);
    check_hint("prefetchnta (%eax)", hint_prefetchnta);
    check_hint("rdsspd %edi", hint_rdsspd);
    CHECK_EQ("lock nopl: SIGILL", emu_catch(lock_nop, NULL, NULL), SIGILL);

    return emu_test_done("hintnop");
}
