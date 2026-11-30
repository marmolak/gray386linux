/*
 * Single-stepping over emulated instructions.
 *
 * With EFLAGS.TF set the CPU traps after each instruction. An emulated
 * instruction raises #UD instead, so the emulator has to raise the
 * single-step trap itself, or a debugger's "stepi" skips an extra
 * instruction.
 *
 * TF is set with popf, which makes the CPU trap after the instruction
 * following the popf: here the one under test.
 */
#include "emu_test.h"
#include <stdint.h>
#include <ucontext.h>

static volatile unsigned long trap_ip;
static volatile int traps;
static uint32_t ss_var;

static void on_trap(int sig, siginfo_t *si, void *ucv)
{
    ucontext_t *uc = ucv;

    (void) sig;
    (void) si;
    if (traps++ == 0)
        trap_ip = uc->uc_mcontext.gregs[REG_EIP];
    /* Stop stepping. */
    uc->uc_mcontext.gregs[REG_EFL] &= ~FL_TF;
}

/* Run INSN with TF set; ss_after_NAME is the address right after it. */
#define SS_FUNC(NAME, INSN)                                                 \
extern const char ss_after_##NAME[];                                        \
static void ss_##NAME(void)                                                 \
{                                                                           \
    __asm__ volatile (                                                      \
        "pushfl\n\t"                                                        \
        "orl $0x100, (%%esp)\n\t"                                           \
        "popfl\n\t"                                                         \
        INSN "\n"                                                           \
        ".globl ss_after_" #NAME "\n"                                       \
        "ss_after_" #NAME ":\n\t"                                           \
        "nop\n\t"                                                           \
        "nop\n\t"                                                           \
        :                                                                   \
        : "S" (&ss_var), "a" (0), "c" (1)                                   \
        : "memory", "cc");                                                  \
}

SS_FUNC(cmpxchg, "lock cmpxchgl %%ecx, (%%esi)")
SS_FUNC(xadd, "lock xaddl %%ecx, (%%esi)")
SS_FUNC(bswap, "bswap %%edx")
SS_FUNC(endbr32, "endbr32")
SS_FUNC(nopl, "nopl 0x0(%%eax,%%eax,1)")

static void run(const char *name, void (*fn)(void), const char *after)
{
    char buf[128];

    traps = 0;
    trap_ip = 0;
    fn();
    snprintf(buf, sizeof(buf), "%s: trapped once", name);
    CHECK_EQ(buf, traps, 1);
    snprintf(buf, sizeof(buf), "%s: trapped right after it", name);
    CHECK_EQ(buf, trap_ip, after);
}

int main(int argc, char **argv)
{
    struct sigaction sa;

    (void) argc;
    (void) argv;

    memset(&sa, 0, sizeof(sa));
    sa.sa_sigaction = on_trap;
    sa.sa_flags = SA_SIGINFO;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGTRAP, &sa, NULL);

    run("cmpxchg", ss_cmpxchg, ss_after_cmpxchg);
    run("xadd", ss_xadd, ss_after_xadd);
    run("bswap", ss_bswap, ss_after_bswap);
    run("endbr32", ss_endbr32, ss_after_endbr32);
    run("nopl", ss_nopl, ss_after_nopl);

    return emu_test_done("singlestep");
}
