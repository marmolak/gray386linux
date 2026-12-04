/*
 * VGA passthrough for the vm86 backend.
 *
 * With EMU2_VGA=1 the DOS program gets the real VGA card instead of the
 * emulated text screen:
 *  - the video memory A0000-BFFFF is mapped from /dev/mem,
 *  - the VGA ports (3B0-3DF, and 1CE-1D0 of the Bochs/QEMU VBE) are
 *    allowed with ioperm(), IN/OUT to them run natively in vm86 mode,
 *  - INT 10h goes to the video BIOS of the card: its ROM is copied to
 *    C0000 and the vectors pointing to it are taken from the real
 *    interrupt table, together with the video part of the BIOS data area
 *    and the extended BIOS data area (the video BIOS of QEMU uses it).
 *
 * Stability:
 *  - The VGA state of the Linux console (registers, palette, font) is
 *    saved first and restored at exit, after a BIOS mode 3 that resets
 *    the extended registers of SVGA cards. The save and restore follow
 *    drivers/video/vgastate.c of the Linux kernel.
 *  - The console is switched to KD_GRAPHICS, so the kernel doesn't draw
 *    on the screen, and switching to another VT is refused while the
 *    program runs (VT_PROCESS). When emu2 is killed with SIGKILL, the
 *    kernel resets the VT to text on the next switch, but the card may
 *    stay in a graphics mode until the next EMU2_VGA run.
 *  - BIOS calls made by the emulator itself time out.
 *  - The console keyboard runs in the raw mode, with key releases, see
 *    rawkbd.c.
 *
 * Requirements: root, the Linux VGA text console (vgacon, not a
 * framebuffer; not a terminal emulator, tmux or a serial line),
 * CONFIG_X86_IOPL_IOPERM and CONFIG_STRICT_DEVMEM=n (to read the real
 * interrupt table).
 */
#define _GNU_SOURCE

#include <errno.h>
#include <fcntl.h>
#include <linux/kd.h>
#include <linux/vt.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/io.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include "dbg.h"
#include "emu.h"
#include "env.h"
#include "rawkbd.h"
#include "vga.h"

#define VRAM_BASE    0xA0000
#define VRAM_SIZE    0x20000
#define ROM_BASE     0xC0000
#define ROM_END      0xE0000 // end of the option ROM area
#define BIOS_TIMEOUT 2000    // ms

static int active;
static int mem_fd = -1;
static int tty_fd = -1;
static uint8_t real_low[0x500]; // real interrupt table and BIOS data area
static uint16_t mem_top = 0xA000;
static uint16_t ebda_seg;

// Option ROMs copied from the real machine.
#define MAX_ROMS 4
static struct
{
    uint32_t start, end;
} roms[MAX_ROMS];
static int num_roms;

// VGA state of the Linux console.
static struct
{
    int valid, have_font;
    uint8_t misc, seq[5], crtc[25], gfx[9], attr[21];
    uint8_t cmap[768];
    uint8_t font[4 * 8192]; // plane 2
} saved;

static uint16_t crtc_port, status_port; // 3D4/3DA or 3B4/3BA

static volatile uint8_t *vram(void)
{
    return memory + VRAM_BASE;
}

static uint8_t rseq(int i)
{
    outb(i, 0x3C4);
    return inb(0x3C5);
}

static void wseq(int i, uint8_t v)
{
    outb(i, 0x3C4);
    outb(v, 0x3C5);
}

static uint8_t rgfx(int i)
{
    outb(i, 0x3CE);
    return inb(0x3CF);
}

static void wgfx(int i, uint8_t v)
{
    outb(i, 0x3CE);
    outb(v, 0x3CF);
}

static uint8_t rcrtc(int i)
{
    outb(i, crtc_port);
    return inb(crtc_port + 1);
}

static void wcrtc(int i, uint8_t v)
{
    outb(i, crtc_port);
    outb(v, crtc_port + 1);
}

// Attribute controller: reading the status register resets the
// index/data flip-flop. Index bit 5 clear blanks the screen.
static uint8_t rattr(int i)
{
    inb(status_port);
    outb(i, 0x3C0);
    return inb(0x3C1);
}

static void wattr(int i, uint8_t v)
{
    inb(status_port);
    outb(i, 0x3C0);
    outb(v, 0x3C0);
}

static void set_ports(uint8_t misc)
{
    crtc_port = (misc & 1) ? 0x3D4 : 0x3B4;
    status_port = crtc_port + 6;
}

// Selects plane 2 (the font) at A0000, as save_vga_text() does.
static void select_font_plane(void)
{
    wseq(2, 0x04);
    wseq(4, 0x06);
    wgfx(4, 0x02);
    wgfx(5, 0x00);
    wgfx(6, 0x05);
}

// save_vga_cmap(), save_vga_mode() and save_vga_text() of vgastate.c.
static void save_state(void)
{
    int i;

    saved.misc = inb(0x3CC);
    set_ports(saved.misc);

    outb(0xFF, 0x3C6);
    outb(0x00, 0x3C7);
    for(i = 0; i < 768; i++)
        saved.cmap[i] = inb(0x3C9);

    for(i = 0; i < 25; i++)
        saved.crtc[i] = rcrtc(i);
    inb(status_port);
    outb(0x00, 0x3C0);
    for(i = 0; i < 21; i++)
        saved.attr[i] = rattr(i);
    inb(status_port);
    outb(0x20, 0x3C0);
    for(i = 0; i < 9; i++)
        saved.gfx[i] = rgfx(i);
    for(i = 0; i < 5; i++)
        saved.seq[i] = rseq(i);

    // The font only exists in a text mode.
    if(saved.attr[0x10] & 1)
        return;

    uint8_t seq1 = saved.seq[1];
    wseq(0, 0x01);
    wseq(1, seq1 | 0x20); // screen off
    wseq(0, 0x03);

    select_font_plane();
    for(i = 0; i < (int)sizeof(saved.font); i++)
        saved.font[i] = vram()[i];
    saved.have_font = 1;

    wseq(2, saved.seq[2]);
    wseq(4, saved.seq[4]);
    wgfx(4, saved.gfx[4]);
    wgfx(5, saved.gfx[5]);
    wgfx(6, saved.gfx[6]);

    wseq(0, 0x01);
    wseq(1, seq1 & ~0x20);
    wseq(0, 0x03);
    wseq(1, seq1);
}

// restore_vga_mode(), restore_vga_text() and restore_vga_cmap().
static void restore_state(void)
{
    int i;

    outb(saved.misc, 0x3C2);
    set_ports(saved.misc);

    wseq(1, saved.seq[1] | 0x20); // screen off
    wseq(0, 0x01);                // sequencer reset
    inb(status_port);
    outb(0x00, 0x3C0);
    for(i = 2; i < 5; i++)
        wseq(i, saved.seq[i]);

    wcrtc(0x11, saved.crtc[0x11] & ~0x80); // unprotect CRTC 0-7
    for(i = 0; i < 25; i++)
        wcrtc(i, saved.crtc[i]);
    for(i = 0; i < 9; i++)
        wgfx(i, saved.gfx[i]);
    for(i = 0; i < 21; i++)
        wattr(i, saved.attr[i]);

    wseq(0, 0x03);
    wseq(1, saved.seq[1] & ~0x20);
    inb(status_port);
    outb(0x20, 0x3C0);

    if(saved.have_font)
    {
        uint8_t seq1 = rseq(1);
        wseq(0, 0x01);
        wseq(1, seq1 | 0x20);
        wseq(0, 0x03);

        wgfx(3, 0x00); // no rotate, plain writes
        wgfx(8, 0xFF);
        wgfx(1, 0x00);
        select_font_plane();
        for(i = 0; i < (int)sizeof(saved.font); i++)
            vram()[i] = saved.font[i];

        wseq(0, 0x01);
        wseq(1, seq1 & ~0x20);
        wseq(0, 0x03);
        for(i = 0; i < 9; i++)
            wgfx(i, saved.gfx[i]);
        wseq(1, seq1);
        wseq(2, saved.seq[2]);
        wseq(4, saved.seq[4]);
    }

    outb(0xFF, 0x3C6);
    outb(0x00, 0x3C8);
    for(i = 0; i < 768; i++)
        outb(saved.cmap[i], 0x3C9);
}

static void read_phys(uint32_t addr, void *buf, size_t len)
{
    if(pread(mem_fd, buf, len, addr) != (ssize_t)len)
        print_error("vga: can't read /dev/mem at %05X: %s\n", addr, strerror(errno));
}

// Size of the option ROM at "addr" (55 AA header), or 0.
static unsigned rom_size(uint32_t addr)
{
    uint8_t hdr[3];
    read_phys(addr, hdr, sizeof(hdr));
    if(hdr[0] != 0x55 || hdr[1] != 0xAA || !hdr[2])
        return 0;
    unsigned size = hdr[2] * 512;
    if(addr + size > ROM_END)
        size = ROM_END - addr;
    return size;
}

static void copy_rom(uint32_t addr, unsigned size)
{
    if(num_roms == MAX_ROMS)
        return;
    read_phys(addr, memory + addr, size);
    roms[num_roms].start = addr;
    roms[num_roms].end = addr + size;
    num_roms++;
    debug(debug_video, "vga: ROM at %05X, %u bytes\n", addr, size);
}

static uint16_t real16(unsigned addr)
{
    return real_low[addr] | (real_low[addr + 1] << 8);
}

// Address in data copied from the real machine: a ROM or the EBDA.
static int is_copied(uint32_t addr)
{
    for(int i = 0; i < num_roms; i++)
        if(addr >= roms[i].start && addr < roms[i].end)
            return 1;
    return ebda_seg && addr >= ebda_seg * 16U && addr < VRAM_BASE;
}

int vga_active(void)
{
    return active;
}

uint16_t vga_mem_top(void)
{
    return mem_top;
}

void vga_probe(void)
{
    const char *env = getenv(ENV_VGA);
    if(!env || !*env || !strcmp(env, "0"))
        return;

    int mode;
    tty_fd = open("/dev/tty", O_RDWR | O_CLOEXEC);
    if(tty_fd < 0 || ioctl(tty_fd, KDGETMODE, &mode) < 0)
        print_error("vga: " ENV_VGA " needs a Linux virtual console (tty1...), not a "
                    "terminal emulator, tmux or a serial line.\n");
    if(mode != KD_TEXT)
        print_error("vga: the console is not in text mode.\n");
    if(!access("/sys/class/graphics/fb0", F_OK))
        print_error("vga: a framebuffer console is active, boot without \"vga=\" "
                    "to use the VGA text console.\n");

    mem_fd = open("/dev/mem", O_RDWR | O_SYNC | O_CLOEXEC);
    if(mem_fd < 0)
        print_error("vga: can't open /dev/mem: %s\n", strerror(errno));

    read_phys(0, real_low, sizeof(real_low));
    if(!real16(0x42))
        print_error("vga: the real interrupt table reads as zeros, the kernel "
                    "needs CONFIG_STRICT_DEVMEM=n.\n");

    // Extended BIOS data area: copy it and keep the DOS memory below it.
    ebda_seg = real16(0x40E);
    if(ebda_seg >= 0x8000 && ebda_seg < 0xA000)
    {
        read_phys(ebda_seg * 16, memory + ebda_seg * 16, VRAM_BASE - ebda_seg * 16);
        mem_top = ebda_seg;
    }
    else
        ebda_seg = 0;

    // Video BIOS, and the ROM INT 10h points to if it's another one
    // (ROMs start at 2KB boundaries).
    unsigned size = rom_size(ROM_BASE);
    if(!size)
        print_error("vga: no video BIOS at C000:0000.\n");
    copy_rom(ROM_BASE, size);
    uint32_t int10 = real16(0x42) * 16 + real16(0x40);
    for(uint32_t a = int10 & ~0x7FF; !is_copied(int10) && a > ROM_BASE && a < ROM_END;
        a -= 0x800)
    {
        size = rom_size(a);
        if(size && a + size > int10)
            copy_rom(a, size);
    }
    if(!is_copied(int10))
        print_error("vga: INT 10h points to %04X:%04X, outside the video BIOS.\n",
                    real16(0x42), real16(0x40));

    // Real video memory, for the program and for the emulator.
    if(mmap((void *)VRAM_BASE, VRAM_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED,
            mem_fd, VRAM_BASE) == MAP_FAILED ||
       mmap(memory + VRAM_BASE, VRAM_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED,
            mem_fd, VRAM_BASE) == MAP_FAILED)
        print_error("vga: can't map the video memory: %s\n", strerror(errno));

    if(ioperm(0x3B0, 0x30, 1) || ioperm(0x1CE, 3, 1))
        print_error("vga: ioperm: %s, the kernel needs CONFIG_X86_IOPL_IOPERM.\n",
                    strerror(errno));

    active = 1;
}

int vga_int10(uint16_t *seg, uint16_t *off)
{
    if(!active)
        return 0;
    *seg = real16(0x42);
    *off = real16(0x40);
    return 1;
}

// Switching to another VT is refused while the program runs.
static void vt_release(int sig)
{
    ioctl(tty_fd, VT_RELDISP, 0);
}

static void vt_acquire(int sig)
{
    ioctl(tty_fd, VT_RELDISP, VT_ACKACQ);
}

static void vga_exit(void)
{
    static int done;
    if(done)
        return;
    done = 1;

    rawkbd_stop();

    // Text mode 3 from the BIOS resets also the extended registers of
    // SVGA cards, then the exact state of the console is put back.
    if(saved.valid)
    {
        vm86_bios_call(0x10, 0x0003, 0, 0, 0, BIOS_TIMEOUT);
        restore_state();
    }

    struct vt_mode vtm = {.mode = VT_AUTO};
    ioctl(tty_fd, KDSETMODE, KD_TEXT);
    ioctl(tty_fd, VT_SETMODE, &vtm);
}

void vga_start(void)
{
    // Vectors pointing to the video BIOS: INT 10h, the graphics fonts
    // (1Fh, 43h) and the original INT 10h of some cards (6Dh).
    static const uint8_t vectors[] = {0x10, 0x1F, 0x43, 0x6D};
    for(unsigned i = 0; i < sizeof(vectors); i++)
    {
        unsigned v = vectors[i] * 4;
        if(is_copied(real16(v + 2) * 16 + real16(v)))
            memcpy(memory + v, real_low + v, 4);
    }

    // Video part of the BIOS data area, EBDA and memory size.
    memcpy(memory + 0x449, real_low + 0x449, 0x467 - 0x449);
    memcpy(memory + 0x484, real_low + 0x484, 0x48B - 0x484);
    memcpy(memory + 0x4A8, real_low + 0x4A8, 4);
    memory[0x410] = (memory[0x410] & ~0x30) | (real_low[0x410] & 0x30);
    put16(0x40E, ebda_seg);
    put16(0x413, mem_top / 64);

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_flags = SA_RESTART;
    sa.sa_handler = vt_release;
    sigaction(SIGUSR1, &sa, 0);
    sa.sa_handler = vt_acquire;
    sigaction(SIGUSR2, &sa, 0);
    atexit(vga_exit);
    struct vt_mode vtm = {.mode = VT_PROCESS, .relsig = SIGUSR1, .acqsig = SIGUSR2};
    if(ioctl(tty_fd, VT_SETMODE, &vtm) < 0 || ioctl(tty_fd, KDSETMODE, KD_GRAPHICS) < 0)
        print_error("vga: can't take the console: %s\n", strerror(errno));

    // In KD_GRAPHICS the kernel doesn't touch the VGA registers anymore.
    save_state();
    saved.valid = 1;

    // Start like DOS, in text mode 3 set by the video BIOS.
    if(vm86_bios_call(0x10, 0x0003, 0, 0, 0, BIOS_TIMEOUT) < 0)
        print_error("vga: the video BIOS doesn't respond (INT 10h AX=0003).\n");

    // The keyboard with presses and releases, see rawkbd.c.
    rawkbd_start();
}

void vga_crash(void)
{
    struct vt_mode vtm = {.mode = VT_AUTO};
    ioctl(tty_fd, KDSETMODE, KD_TEXT);
    ioctl(tty_fd, VT_SETMODE, &vtm);
}

void vga_putch(uint8_t ch)
{
    unsigned page = memory[0x462];
    vm86_bios_call(0x10, 0x0E00 | ch, (page << 8) | 0x07, 0, 0, BIOS_TIMEOUT);
}

unsigned vga_get_col(void)
{
    return memory[0x450 + 2 * (memory[0x462] & 7)];
}
