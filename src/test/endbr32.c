#include "emu_test.h"

static void call_endbr32(void)
{
    __asm__ volatile ("endbr32");
}

int main(int argc, char **argv)
{
    (void) argc;
    (void) argv;

    call_endbr32();
    /* Killed by SIGILL otherwise. */
    CHECK("endbr32 skipped", 1);

    return emu_test_done("endbr32");
}
