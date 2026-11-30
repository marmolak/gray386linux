/*
 * Memory safety of the emulated instructions.
 *
 * Faults must raise SIGSEGV (not oops the kernel or give SIGILL), and
 * writes must respect page protection and copy-on-write: the i386
 * ignores write protection in kernel mode (no CR0.WP), so an emulator
 * writing through the user address would modify pages shared with
 * another process or the page cache.
 */
#include "emu_test.h"
#include <fcntl.h>
#include <stdint.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

static long page_size;

static uint32_t cmpxchg32(volatile void *p, uint32_t old, uint32_t new)
{
    __asm__ volatile ("lock cmpxchgl %2, (%3)"
                      : "+a" (old), "+m" (*(volatile uint32_t *)p)
                      : "r" (new), "r" (p)
                      : "memory", "cc");
    return old;
}

static uint32_t xadd32(volatile void *p, uint32_t add)
{
    __asm__ volatile ("lock xaddl %0, (%2)"
                      : "+r" (add), "+m" (*(volatile uint32_t *)p)
                      : "r" (p)
                      : "memory", "cc");
    return add;
}

static uint32_t peek32(const volatile void *p)
{
    uint32_t v;

    memcpy(&v, (const void *)p, sizeof(v));
    return v;
}

static void poke32(volatile void *p, uint32_t v)
{
    memcpy((void *)p, &v, sizeof(v));
}

/* emu_catch() callbacks: arg is the address to operate on. */
static void do_cmpxchg_equal(void *p)
{
    cmpxchg32(p, peek32(p), 0x99999999);
}

static void do_cmpxchg_at(void *p)
{
    cmpxchg32(p, 0, 0x99999999);
}

static void do_xadd_at(void *p)
{
    xadd32(p, 1);
}

static void expect_segv(const char *name, void (*fn)(void *), void *p,
                        void *addr, int code)
{
    char buf[128];
    siginfo_t si;
    int sig;

    sig = emu_catch(fn, p, &si);
    snprintf(buf, sizeof(buf), "%s: SIGSEGV", name);
    if (!CHECK_EQ(buf, sig, SIGSEGV))
        return;
    snprintf(buf, sizeof(buf), "%s: si_addr", name);
    CHECK_EQ(buf, si.si_addr, addr);
    if (code) {
        snprintf(buf, sizeof(buf), "%s: si_code", name);
        CHECK_EQ(buf, si.si_code, code);
    }
}

static void test_bad_addresses(void)
{
    expect_segv("cmpxchg at 0x1000", do_cmpxchg_at, (void *)0x1000,
                (void *)0x1000, SEGV_MAPERR);
    expect_segv("xadd at 0x1000", do_xadd_at, (void *)0x1000,
                (void *)0x1000, SEGV_MAPERR);
    /* Kernel space on the target. */
    expect_segv("cmpxchg at 0xc0001000", do_cmpxchg_at, (void *)0xc0001000,
                (void *)0xc0001000, 0);
}

static void test_readonly(void)
{
    char *p = mmap(NULL, page_size, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);

    if (!CHECK("read-only: mmap", p != MAP_FAILED))
        return;
    poke32(p, 0x11111111);
    mprotect(p, page_size, PROT_READ);

    expect_segv("read-only: cmpxchg equal", do_cmpxchg_equal, p, p,
                SEGV_ACCERR);
    /* cmpxchg always writes, so it faults even when not equal. */
    expect_segv("read-only: cmpxchg not equal", do_cmpxchg_at, p, p,
                SEGV_ACCERR);
    expect_segv("read-only: xadd", do_xadd_at, p, p, SEGV_ACCERR);
    CHECK_EQ("read-only: unchanged", peek32(p), 0x11111111);
    munmap(p, page_size);
}

/* A private copy-on-write page after fork() must stay private. */
static volatile uint32_t cow_var;

static void test_fork_cow(void)
{
    int status;
    pid_t pid;

    /* The child modifies, the parent must not see it. */
    cow_var = 100;
    pid = fork();
    if (pid == 0) {
        cmpxchg32(&cow_var, 100, 200);
        xadd32(&cow_var, 5);
        _exit(cow_var == 205 ? 0 : 1);
    }
    waitpid(pid, &status, 0);
    CHECK("fork: child sees its writes",
          WIFEXITED(status) && WEXITSTATUS(status) == 0);
    CHECK_EQ("fork: parent unchanged by child", cow_var, 100);

    /* The parent modifies, the child must not see it. */
    {
        int fds[2];
        char c = 0;

        if (!CHECK("fork: pipe", pipe(fds) == 0))
            return;
        pid = fork();
        if (pid == 0) {
            close(fds[1]);
            if (read(fds[0], &c, 1) != 1)
                _exit(2);
            _exit(cow_var == 100 ? 0 : 1);
        }
        close(fds[0]);
        cmpxchg32(&cow_var, 100, 300);
        xadd32(&cow_var, 5);
        if (write(fds[1], &c, 1) != 1)
            c = 1;
        close(fds[1]);
        waitpid(pid, &status, 0);
        CHECK("fork: child unchanged by parent",
              WIFEXITED(status) && WEXITSTATUS(status) == 0);
        CHECK_EQ("fork: parent sees its writes", cow_var, 305);
    }
}

static int make_temp_file(char *path, size_t len)
{
    const char *dirs[] = { getenv("TMPDIR"), "/tmp", "." };
    unsigned int i;
    int fd;

    for (i = 0; i < 3; i++) {
        if (!dirs[i])
            continue;
        snprintf(path, len, "%s/emu_memsafe_XXXXXX", dirs[i]);
        fd = mkstemp(path);
        if (fd >= 0)
            return fd;
    }
    return -1;
}

static uint32_t file_value(int fd)
{
    uint32_t v = 0;

    if (pread(fd, &v, sizeof(v), 0) != sizeof(v))
        return 0xdeadbeef;
    return v;
}

static void test_file_mappings(void)
{
    char path[256];
    uint32_t v = 0x11111111;
    char *p;
    int fd;

    fd = make_temp_file(path, sizeof(path));
    if (!CHECK("file: create temporary file", fd >= 0))
        return;
    unlink(path);
    if (!CHECK("file: write", write(fd, &v, sizeof(v)) == sizeof(v) &&
               ftruncate(fd, page_size) == 0))
        goto out;

    /* MAP_PRIVATE, writable: the write goes to a private copy. */
    p = mmap(NULL, page_size, PROT_READ | PROT_WRITE, MAP_PRIVATE, fd, 0);
    if (CHECK("file: mmap private", p != MAP_FAILED)) {
        CHECK_EQ("file private: cmpxchg", cmpxchg32(p, 0x11111111,
                                                    0x22222222), 0x11111111);
        CHECK_EQ("file private: mapping changed", peek32(p), 0x22222222);
        CHECK_EQ("file private: file unchanged", file_value(fd), 0x11111111);
        munmap(p, page_size);
    }

    /* MAP_PRIVATE, read-only: no write at all. */
    p = mmap(NULL, page_size, PROT_READ, MAP_PRIVATE, fd, 0);
    if (CHECK("file: mmap private read-only", p != MAP_FAILED)) {
        expect_segv("file private read-only: cmpxchg", do_cmpxchg_equal, p,
                    p, SEGV_ACCERR);
        CHECK_EQ("file private read-only: file unchanged", file_value(fd),
                 0x11111111);
        munmap(p, page_size);
    }

    /* MAP_SHARED, writable: the write must reach the file. */
    p = mmap(NULL, page_size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (CHECK("file: mmap shared", p != MAP_FAILED)) {
        cmpxchg32(p, 0x11111111, 0x33333333);
        xadd32(p, 1);
        CHECK_EQ("file shared: file changed", file_value(fd), 0x33333334);
        munmap(p, page_size);
    }
out:
    close(fd);
}

/* An operand crossing a page boundary. */
static void test_page_crossing(void)
{
    char *p = mmap(NULL, 2 * page_size, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    char *op;

    if (!CHECK("crossing: mmap", p != MAP_FAILED))
        return;
    op = p + page_size - 2;

    poke32(op, 0x44332211);
    CHECK_EQ("crossing: cmpxchg", cmpxchg32(op, 0x44332211, 0x88776655),
             0x44332211);
    CHECK_EQ("crossing: cmpxchg stored both halves", peek32(op), 0x88776655);
    CHECK_EQ("crossing: xadd", xadd32(op, 0x01010101), 0x88776655);
    CHECK_EQ("crossing: xadd stored both halves", peek32(op), 0x89786756);

    /* Second page inaccessible: fault on it, first half unchanged. */
    mprotect(p + page_size, page_size, PROT_NONE);
    expect_segv("crossing, 2nd page none: cmpxchg", do_cmpxchg_equal, op,
                p + page_size, SEGV_ACCERR);
    CHECK_EQ("crossing, 2nd page none: 1st half unchanged",
             *(volatile uint16_t *)op, 0x6756);

    /* First page inaccessible: fault on the operand address. */
    mprotect(p + page_size, page_size, PROT_READ | PROT_WRITE);
    mprotect(p, page_size, PROT_NONE);
    expect_segv("crossing, 1st page none: cmpxchg", do_cmpxchg_at, op, op,
                SEGV_ACCERR);
    CHECK_EQ("crossing, 1st page none: 2nd half unchanged",
             *(volatile uint16_t *)(p + page_size), 0x8978);

    munmap(p, 2 * page_size);
}

/* Instructions at the very end of an executable page. */
static char *code_end;          /* end of the executable page */

static unsigned long call_code(const unsigned char *bytes, size_t len,
                               unsigned long eax)
{
    memcpy(code_end - len, bytes, len);
    __asm__ volatile ("call *%1"
                      : "+a" (eax)
                      : "r" (code_end - len)
                      : "ecx", "edx", "memory", "cc");
    return eax;
}

static void call_truncated(void *arg)
{
    /* lock cmpxchg with its ModRM byte on the next, inaccessible page. */
    static const unsigned char insn[] = { 0xf0, 0x0f, 0xb1 };

    (void) arg;
    call_code(insn, sizeof(insn), 0);
}

static void test_code_at_page_end(void)
{
    static const unsigned char bswap_ret[] = { 0x0f, 0xc8, 0xc3 };
    static const unsigned char endbr_ret[] = { 0xf3, 0x0f, 0x1e, 0xfb,
                                               0xc3 };
    char *p = mmap(NULL, 2 * page_size, PROT_READ | PROT_WRITE | PROT_EXEC,
                   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);

    if (!CHECK("page end: mmap", p != MAP_FAILED))
        return;
    mprotect(p + page_size, page_size, PROT_NONE);
    code_end = p + page_size;

    CHECK_EQ("page end: bswap", call_code(bswap_ret, sizeof(bswap_ret),
                                          0x11223344), 0x44332211);
    CHECK_EQ("page end: endbr32", call_code(endbr_ret, sizeof(endbr_ret),
                                            0x1234), 0x1234);
    expect_segv("page end: truncated instruction", call_truncated, NULL,
                p + page_size, 0);

    munmap(p, 2 * page_size);
}

int main(int argc, char **argv)
{
    (void) argc;
    (void) argv;

    page_size = sysconf(_SC_PAGESIZE);

    test_bad_addresses();
    test_readonly();
    test_fork_cow();
    test_file_mappings();
    test_page_crossing();
    test_code_at_page_end();

    return emu_test_done("memsafe");
}
