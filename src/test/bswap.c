#include "emu_test.h"

#define TEST_DEFINE_BSWAP32(W, DEST)                            \
static unsigned long test_bswap32_##W(unsigned long val)        \
{                                                               \
    __asm__ volatile (                                          \
        "bswap %0\n\t"                                          \
        : #DEST (val)                                           \
        : /* no input */                                        \
        : /* no clobbering */                                   \
    );                                                          \
    return val;                                                 \
}

#define TEST_VAL1       0xAA00FFBBUL
#define TEST_VAL1_RES   0xBBFF00AAUL

#define TEST_VAL2       0xDEADBEEFUL
#define TEST_VAL2_RES   0xEFBEADDEUL

TEST_DEFINE_BSWAP32(ax, +a)
TEST_DEFINE_BSWAP32(bx, +b)
TEST_DEFINE_BSWAP32(cx, +c)
TEST_DEFINE_BSWAP32(dx, +d)
TEST_DEFINE_BSWAP32(si, +S)
TEST_DEFINE_BSWAP32(di, +D)

#define TEST_BSWAP32(W) do {                                            \
    CHECK_EQ("bswap %e" #W " val1", test_bswap32_##W(TEST_VAL1),        \
             TEST_VAL1_RES);                                            \
    CHECK_EQ("bswap %e" #W " val2", test_bswap32_##W(TEST_VAL2),        \
             TEST_VAL2_RES);                                            \
} while (0)

/* ebp may be used as an ordinary register (-fomit-frame-pointer). */
static unsigned long test_bswap32_bp(unsigned long val)
{
    unsigned long out;

    __asm__ volatile (
        "pushl %%ebp\n\t"
        "movl %1, %%ebp\n\t"
        "bswap %%ebp\n\t"
        "movl %%ebp, %0\n\t"
        "popl %%ebp\n\t"
        : "=c" (out)
        : "a" (val)
        : "memory");
    return out;
}

/* bswap %esp, read the result and swap it back right away. */
static void test_bswap32_sp(void)
{
    unsigned long before, swapped, after;

    __asm__ volatile (
        "movl %%esp, %0\n\t"
        "bswap %%esp\n\t"
        "movl %%esp, %1\n\t"
        "bswap %%esp\n\t"
        "movl %%esp, %2\n\t"
        : "=&a" (before), "=&c" (swapped), "=&d" (after)
        :
        : "memory");

    CHECK_EQ("bswap %esp", swapped, __builtin_bswap32(before));
    CHECK_EQ("bswap %esp twice restores it", after, before);
}

int main(int argc, char **argv)
{
    (void) argc;
    (void) argv;

    TEST_BSWAP32(ax);
    TEST_BSWAP32(bx);
    TEST_BSWAP32(cx);
    TEST_BSWAP32(dx);
    TEST_BSWAP32(si);
    TEST_BSWAP32(di);
    TEST_BSWAP32(bp);
    test_bswap32_sp();

    return emu_test_done("bswap");
}
