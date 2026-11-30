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

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>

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

static inline int emu_test_done(const char *test)
{
    printf("%s: %d checks, %d failed\n", test, emu_test_checks,
           emu_test_failures);
    return emu_test_failures ? EXIT_FAILURE : EXIT_SUCCESS;
}

#endif /* EMU_TEST_H */
