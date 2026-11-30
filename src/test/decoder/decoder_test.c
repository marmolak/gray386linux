/*
 * Unit test of i486_emu_decode() (arch/x86/kernel/i486_emu_decode.c).
 *
 * The expected values of the table were checked against objdump.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "i486_emu_insn.h"

#define N       I486_REG_NONE
#define LOCK    I486_PFX_LOCK
#define OPSZ    I486_PFX_OPSIZE
#define REP     I486_PFX_REP
#define SEG     I486_PFX_SEG

#define CX      I486_OP_CMPXCHG
#define XA      I486_OP_XADD
#define BS      I486_OP_BSWAP
#define NOP     I486_OP_NOP

struct tcase {
    const char *name;
    const char *bytes;          /* hex */
    int op;
    unsigned int prefixes;
    int size;
    int reg;
    int is_mem;
    int rm;                     /* register operand, !is_mem */
    int base, index, scale;     /* memory operand, is_mem */
    int disp;
};

static const struct tcase cases[] = {
    /* cmpxchg, all addressing forms */
    { "lock cmpxchg %edx,(%ebx)", "f00fb113", CX, LOCK, 4, 2, 1, 0, 3, N, 0, 0 },
    { "cmpxchg %ecx,%eax", "0fb1c8", CX, 0, 4, 1, 0, 0, N, N, 0, 0 },
    { "lock cmpxchg %esi,-0x4(%ebp)", "f00fb175fc", CX, LOCK, 4, 6, 1, 0, 5, N, 0, -4 },
    { "lock cmpxchg %edi,0x12345678(%edx)", "f00fb1ba78563412", CX, LOCK, 4, 7, 1, 0, 2, N, 0, 0x12345678 },
    { "lock cmpxchg %edx,0x80cd224", "f00fb11524d20c08", CX, LOCK, 4, 2, 1, 0, N, N, 0, 0x80cd224 },
    { "lock cmpxchg %eax,(%esp)", "f00fb10424", CX, LOCK, 4, 0, 1, 0, 4, N, 0, 0 },
    { "lock cmpxchg %eax,0x8(%esp)", "f00fb1442408", CX, LOCK, 4, 0, 1, 0, 4, N, 0, 8 },
    { "lock cmpxchg %ecx,(%ebx,%esi,4)", "f00fb10cb3", CX, LOCK, 4, 1, 1, 0, 3, 6, 2, 0 },
    { "lock cmpxchg %ecx,-0x80(%eax,%edi,8)", "f00fb14cf880", CX, LOCK, 4, 1, 1, 0, 0, 7, 3, -128 },
    { "lock cmpxchg %ecx,0x1000(,%esi,2)", "f00fb10c7500100000", CX, LOCK, 4, 1, 1, 0, N, 6, 1, 0x1000 },
    { "lock cmpxchg %ecx,0x0(%ebp)", "f00fb14d00", CX, LOCK, 4, 1, 1, 0, 5, N, 0, 0 },
    { "lock cmpxchg %ecx,-0x10000(%ebp,%ebx,1)", "f00fb18c1d0000ffff", CX, LOCK, 4, 1, 1, 0, 5, 3, 0, -0x10000 },
    { "lock cmpxchg %ecx,0x4(%esp) (SIB, no index)", "f00fb14c2404", CX, LOCK, 4, 1, 1, 0, 4, N, 0, 4 },

    /* xadd */
    { "lock xadd %eax,(%ebx)", "f00fc103", XA, LOCK, 4, 0, 1, 0, 3, N, 0, 0 },
    { "xadd %edx,%edx", "0fc1d2", XA, 0, 4, 2, 0, 2, N, N, 0, 0 },
    { "lock xadd %ebp,0x7f(%ebp,%ebp,1)", "f00fc16c2d7f", XA, LOCK, 4, 5, 1, 0, 5, 5, 0, 127 },

    /* operand sizes */
    { "lock cmpxchg %cl,0x1(%esi)", "f00fb04e01", CX, LOCK, 1, 1, 1, 0, 6, N, 0, 1 },
    { "cmpxchg %ch,%bh", "0fb0ef", CX, 0, 1, 5, 0, 7, N, N, 0, 0 },
    { "lock cmpxchg %cx,0x2(%esi)", "66f00fb14e02", CX, LOCK | OPSZ, 2, 1, 1, 0, 6, N, 0, 2 },
    { "lock xadd %cl,0x1(%esi)", "f00fc04e01", XA, LOCK, 1, 1, 1, 0, 6, N, 0, 1 },
    { "xadd %ax,%cx", "660fc1c1", XA, OPSZ, 2, 0, 0, 1, N, N, 0, 0 },
    { "xadd %al,%cl (66 ignored)", "660fc0c1", XA, OPSZ, 1, 0, 0, 1, N, N, 0, 0 },

    /* segment override: decoded, rejected by the executor */
    { "lock cmpxchg %ecx,%gs:(%edx)", "65f00fb10a", CX, LOCK | SEG, 4, 1, 1, 0, 2, N, 0, 0 },

    /* bswap */
    { "bswap %eax", "0fc8", BS, 0, 4, 0, 0, 0, N, N, 0, 0 },
    { "bswap %esp", "0fcc", BS, 0, 4, 4, 0, 0, N, N, 0, 0 },
    { "bswap %ebp", "0fcd", BS, 0, 4, 5, 0, 0, N, N, 0, 0 },
    { "bswap %edi", "0fcf", BS, 0, 4, 7, 0, 0, N, N, 0, 0 },

    /* hint NOPs */
    { "endbr32", "f30f1efb", NOP, REP, 4, 7, 0, 3, N, N, 0, 0 },
    { "endbr64", "f30f1efa", NOP, REP, 4, 7, 0, 2, N, N, 0, 0 },
    { "nopl (%eax)", "0f1f00", NOP, 0, 4, 0, 1, 0, 0, N, 0, 0 },
    { "nopl 0x0(%eax,%eax,1)", "0f1f440000", NOP, 0, 4, 0, 1, 0, 0, 0, 0, 0 },
    { "nopw 0x0(%eax,%eax,1)", "660f1f840000000000", NOP, OPSZ, 2, 0, 1, 0, 0, 0, 0, 0 },
    { "nopw %cs:0x0(%eax,%eax,1)", "2e660f1f840000000000", NOP, SEG | OPSZ, 2, 0, 1, 0, 0, 0, 0, 0 },
    { "prefetchnta (%ebx)", "0f1803", NOP, 0, 4, 0, 1, 0, 3, N, 0, 0 },
    { "rdsspd %eax", "f30f1ec8", NOP, REP, 4, 1, 0, 0, N, N, 0, 0 },
    /* 12 prefixes + 3 bytes: exactly the 15 byte limit */
    { "nopw with 12 prefixes", "6666666666666666666666660f1f00", NOP, OPSZ, 2, 0, 1, 0, 0, N, 0, 0 },
};

/* Instructions the decoder must refuse. */
static const struct {
    const char *name;
    const char *bytes;
} unsupported[] = {
    { "ud2", "0f0b" },
    { "nop (one byte)", "90" },
    { "cpuid", "0fa2" },
    { "cmpxchg8b (%esi)", "0fc70e" },
    { "invd", "0f08" },
    { "nopw with 13 prefixes (16 bytes)", "666666666666666666666666660f1f00" },
    { "bswap with 15 prefixes", "6666666666666666666666666666660fc8" },
};

static int checks, failures;

static void fail(const char *name, const char *what, long got, long exp)
{
    failures++;
    printf("FAIL: %s: %s: got %ld (0x%lx), expected %ld (0x%lx)\n", name,
           what, got, (unsigned long)got, exp, (unsigned long)exp);
}

#define EXPECT(name, what, got, exp) do {                       \
    checks++;                                                   \
    if ((long)(got) != (long)(exp))                             \
        fail((name), (what), (long)(got), (long)(exp));         \
} while (0)

static int parse_hex(const char *hex, unsigned char *buf)
{
    int n = 0;

    while (hex[0] && hex[1]) {
        unsigned int b;

        sscanf(hex, "%2x", &b);
        buf[n++] = b;
        hex += 2;
    }
    return n;
}

/* Decode from a buffer of exactly avail bytes, so ASan sees overreads. */
static int decode(const unsigned char *bytes, int avail,
                  struct i486_insn *insn)
{
    unsigned char *buf = malloc(avail ? avail : 1);
    int ret;

    memcpy(buf, bytes, avail);
    ret = i486_emu_decode(buf, avail, insn);
    free(buf);
    return ret;
}

static void test_case(const struct tcase *t)
{
    unsigned char bytes[32];
    struct i486_insn insn;
    int len, avail, ret;

    len = parse_hex(t->bytes, bytes);
    ret = decode(bytes, len, &insn);
    EXPECT(t->name, "return", ret, 0);
    if (ret)
        return;

    EXPECT(t->name, "len", insn.len, len);
    EXPECT(t->name, "op", insn.op, t->op);
    EXPECT(t->name, "prefixes", insn.prefixes, t->prefixes);
    EXPECT(t->name, "size", insn.size, t->size);
    EXPECT(t->name, "reg", insn.reg, t->reg);
    if (t->op != I486_OP_BSWAP) {
        EXPECT(t->name, "is_mem", insn.is_mem, t->is_mem);
        if (t->is_mem) {
            EXPECT(t->name, "base", insn.base, t->base);
            EXPECT(t->name, "index", insn.index, t->index);
            EXPECT(t->name, "scale", insn.scale, t->scale);
            EXPECT(t->name, "disp", insn.disp, t->disp);
        } else {
            EXPECT(t->name, "rm", insn.rm, t->rm);
        }
    }

    /* More bytes after the instruction change nothing. */
    memset(bytes + len, 0xcc, sizeof(bytes) - len);
    ret = decode(bytes, sizeof(bytes), &insn);
    EXPECT(t->name, "len with trailing bytes", insn.len, len);

    /* Every truncation needs one more byte. */
    for (avail = 0; avail < len; avail++) {
        char what[64];

        snprintf(what, sizeof(what), "truncated to %d bytes", avail);
        EXPECT(t->name, what, decode(bytes, avail, &insn), -EFAULT);
    }
}

/* Random input: no overreads, sane results. */
static void fuzz(void)
{
    unsigned char bytes[I486_INSN_MAX_LEN + 4];
    struct i486_insn insn;
    int i, j, avail, ret;

    srand(1);
    for (i = 0; i < 200000; i++) {
        for (j = 0; j < (int)sizeof(bytes); j++)
            bytes[j] = rand();
        /* Bias towards the emulated opcodes. */
        if (i & 1) {
            bytes[i & 2 ? 1 : 0] = 0x0f;
            bytes[i & 2 ? 2 : 1] = (unsigned char[]){ 0xb0, 0xb1, 0xc0,
                0xc1, 0xc8, 0xcc, 0x1e, 0x1f }[rand() % 8];
        }
        avail = rand() % (sizeof(bytes) + 1);

        ret = decode(bytes, avail, &insn);
        checks++;
        if (ret != 0 && ret != -EFAULT && ret != -EOPNOTSUPP) {
            fail("fuzz", "return", ret, 0);
            return;
        }
        if (ret == 0 && (insn.len < 2 || insn.len > avail ||
                         insn.len > I486_INSN_MAX_LEN)) {
            fail("fuzz", "len", insn.len, avail);
            return;
        }
    }
}

int main(void)
{
    unsigned char bytes[32];
    struct i486_insn insn;
    unsigned int i;
    int len;

    for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
        test_case(&cases[i]);

    for (i = 0; i < sizeof(unsupported) / sizeof(unsupported[0]); i++) {
        len = parse_hex(unsupported[i].bytes, bytes);
        EXPECT(unsupported[i].name, "return", decode(bytes, len, &insn),
               -EOPNOTSUPP);
    }

    fuzz();

    printf("decoder: %d checks, %d failed\n", checks, failures);
    return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
