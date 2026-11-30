/*
 * Minimal test helpers for the i486 instruction emulator tests.
 *
 * Every check prints PASS or FAIL. A test ends with
 * "return emu_test_done(name);", which prints a summary and returns a
 * non-zero exit status when any check failed.
 */
#ifndef EMU_TEST_H
#define EMU_TEST_H

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <setjmp.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* EFLAGS bits. */
#define FL_CF		0x0001UL
#define FL_PF		0x0004UL
#define FL_AF		0x0010UL
#define FL_ZF		0x0040UL
#define FL_SF		0x0080UL
#define FL_TF		0x0100UL
#define FL_OF		0x0800UL
#define FL_ARITH	(FL_CF | FL_PF | FL_AF | FL_ZF | FL_SF | FL_OF)

static int emu_test_checks;
static int emu_test_failures;

static inline bool emu_check(const char *name, bool ok)
{
    emu_test_checks++;
    if (!ok)
        emu_test_failures++;
    printf("%s: %s\n", ok ? "PASS" : "FAIL", name);
    fflush(stdout);
    return ok;
}

static inline bool emu_check_eq(const char *name, unsigned long got,
                                unsigned long expected)
{
    bool ok = got == expected;

    emu_check(name, ok);
    if (!ok)
        printf("      got 0x%lx, expected 0x%lx\n", got, expected);
    return ok;
}

#define CHECK(name, expr)               emu_check((name), !!(expr))
#define CHECK_EQ(name, got, expected)   \
    emu_check_eq((name), (unsigned long)(got), (unsigned long)(expected))

static sigjmp_buf emu_catch_jmp;
static siginfo_t emu_catch_info;

static void emu_catch_handler(int sig, siginfo_t *info, void *uc)
{
    (void) uc;
    memcpy(&emu_catch_info, info, sizeof(emu_catch_info));
    siglongjmp(emu_catch_jmp, sig);
}

/*
 * Run fn(arg) and catch SIGSEGV, SIGILL and SIGBUS raised by it.
 * Returns the signal number, or 0 when fn returned normally. The
 * siginfo of the signal is stored in *info when info is not NULL.
 */
static inline int emu_catch(void (*fn)(void *), void *arg, siginfo_t *info)
{
    static const int sigs[] = { SIGSEGV, SIGILL, SIGBUS };
    struct sigaction sa, old[3];
    volatile int sig;
    int i;

    memset(&sa, 0, sizeof(sa));
    sa.sa_sigaction = emu_catch_handler;
    sa.sa_flags = SA_SIGINFO;
    sigemptyset(&sa.sa_mask);
    for (i = 0; i < 3; i++)
        sigaction(sigs[i], &sa, &old[i]);

    sig = sigsetjmp(emu_catch_jmp, 1);
    if (sig == 0)
        fn(arg);

    for (i = 0; i < 3; i++)
        sigaction(sigs[i], &old[i], NULL);
    if (info)
        memcpy(info, &emu_catch_info, sizeof(*info));
    return sig;
}

static inline int emu_test_done(const char *test)
{
    printf("%s: %d checks, %d failed\n", test, emu_test_checks,
           emu_test_failures);
    return emu_test_failures ? EXIT_FAILURE : EXIT_SUCCESS;
}

#endif /* EMU_TEST_H */
