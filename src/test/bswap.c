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

    return emu_test_done("bswap");
}
