/*
 * Raw keyboard of the Linux console for the vm86 backend.
 *
 * With the VGA passthrough (vga.c) the program runs on a Linux virtual
 * console. There the keyboard is switched to K_RAW, so /dev/tty gives
 * the real PC scan codes (set 1), key presses and releases, instead of
 * characters and escape sequences without releases.
 *
 * Each scan code goes to the program like from the keyboard controller:
 * it is put to port 60h and IRQ 1 is raised. The next one follows after
 * the end of interrupt (OUT 20h) or the next timer tick. A program with
 * its own INT 9 handler sees all presses and releases. Otherwise INT 9
 * is the BIOS handler here, it does what the PC BIOS does: keeps the
 * shift flags in the BIOS data area (40:17, 40:18, 40:96), translates
 * the scan codes to the BIOS key codes and puts them to the keyboard
 * buffer at 40:1E, which INT 16h and the DOS console read.
 *
 * When the emulator itself waits for a key (INT 16h, DOS console), the
 * scan codes are handled at once: by the BIOS handler, or by a nested
 * call of the INT 9 handler of the program.
 *
 * The console keymap is not used, the keys are those of the US layout,
 * like in DOS without KEYB. Ctrl+Alt+Del ends the emulator. The kernel
 * doesn't handle any key in K_RAW mode, except the magic SysRq keys:
 * Alt+SysRq+R puts the keyboard back to the normal mode by hand.
 */
#define _GNU_SOURCE

#include <errno.h>
#include <fcntl.h>
#include <linux/kd.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/time.h>
#include <termios.h>
#include <unistd.h>

#include "dbg.h"
#include "emu.h"
#include "env.h"
#include "rawkbd.h"
#include "vga.h"

#define INT9_TIMEOUT 500 // ms, nested call of the INT 9 handler

volatile sig_atomic_t rawkbd_signal;

static int active;
static int kbd_fd = -1;
static int old_kbmode = K_XLATE;
static struct termios old_tio;

// Scan codes read from the console, not yet given to the program.
static uint8_t fifo[256];
static unsigned fifo_head, fifo_tail;

static uint8_t port60;    // last scan code given to the program
static int in_flight;     // ... with IRQ 1 raised, not yet read
static int bios_pending;  // ... not yet seen by the BIOS INT 9 handler
static int stale_ticks;   // timer ticks since it was raised
static int in_sync;       // the emulator handles the scan codes itself
static int e1_skip;       // rest of the Pause key sequence
static int emerg_ctrl, emerg_alt;

// BIOS data area.
#define KB_FLAG   0x417 // shift and lock states
#define KB_FLAG_1 0x418 // keys held down
#define KB_FLAG_3 0x496 // E0 prefix, right Ctrl and Alt, 101 keys
#define BUF_HEAD  0x41A
#define BUF_TAIL  0x41C
#define BUF_START 0x1E
#define BUF_END   0x3E

// BIOS key codes for the scan codes 00-58h: normal, Shift, Ctrl, Alt.
// 0 is no key. The keypad (47h-53h) is handled apart.
static const uint16_t keys[0x59][4] = {
    [0x01] = {0x011B, 0x011B, 0x011B, 0x0100}, // Esc
    [0x02] = {0x0231, 0x0221, 0x0000, 0x7800}, // 1 !
    [0x03] = {0x0332, 0x0340, 0x0300, 0x7900}, // 2 @
    [0x04] = {0x0433, 0x0423, 0x0000, 0x7A00}, // 3 #
    [0x05] = {0x0534, 0x0524, 0x0000, 0x7B00}, // 4 $
    [0x06] = {0x0635, 0x0625, 0x0000, 0x7C00}, // 5 %
    [0x07] = {0x0736, 0x075E, 0x071E, 0x7D00}, // 6 ^
    [0x08] = {0x0837, 0x0826, 0x0000, 0x7E00}, // 7 &
    [0x09] = {0x0938, 0x092A, 0x0000, 0x7F00}, // 8 *
    [0x0A] = {0x0A39, 0x0A28, 0x0000, 0x8000}, // 9 (
    [0x0B] = {0x0B30, 0x0B29, 0x0000, 0x8100}, // 0 )
    [0x0C] = {0x0C2D, 0x0C5F, 0x0C1F, 0x8200}, // - _
    [0x0D] = {0x0D3D, 0x0D2B, 0x0000, 0x8300}, // = +
    [0x0E] = {0x0E08, 0x0E08, 0x0E7F, 0x0E00}, // Backspace
    [0x0F] = {0x0F09, 0x0F00, 0x9400, 0xA500}, // Tab
    [0x10] = {0x1071, 0x1051, 0x1011, 0x1000}, // q
    [0x11] = {0x1177, 0x1157, 0x1117, 0x1100}, // w
    [0x12] = {0x1265, 0x1245, 0x1205, 0x1200}, // e
    [0x13] = {0x1372, 0x1352, 0x1312, 0x1300}, // r
    [0x14] = {0x1474, 0x1454, 0x1414, 0x1400}, // t
    [0x15] = {0x1579, 0x1559, 0x1519, 0x1500}, // y
    [0x16] = {0x1675, 0x1655, 0x1615, 0x1600}, // u
    [0x17] = {0x1769, 0x1749, 0x1709, 0x1700}, // i
    [0x18] = {0x186F, 0x184F, 0x180F, 0x1800}, // o
    [0x19] = {0x1970, 0x1950, 0x1910, 0x1900}, // p
    [0x1A] = {0x1A5B, 0x1A7B, 0x1A1B, 0x1A00}, // [ {
    [0x1B] = {0x1B5D, 0x1B7D, 0x1B1D, 0x1B00}, // ] }
    [0x1C] = {0x1C0D, 0x1C0D, 0x1C0A, 0x1C00}, // Enter
    [0x1E] = {0x1E61, 0x1E41, 0x1E01, 0x1E00}, // a
    [0x1F] = {0x1F73, 0x1F53, 0x1F13, 0x1F00}, // s
    [0x20] = {0x2064, 0x2044, 0x2004, 0x2000}, // d
    [0x21] = {0x2166, 0x2146, 0x2106, 0x2100}, // f
    [0x22] = {0x2267, 0x2247, 0x2207, 0x2200}, // g
    [0x23] = {0x2368, 0x2348, 0x2308, 0x2300}, // h
    [0x24] = {0x246A, 0x244A, 0x240A, 0x2400}, // j
    [0x25] = {0x256B, 0x254B, 0x250B, 0x2500}, // k
    [0x26] = {0x266C, 0x264C, 0x260C, 0x2600}, // l
    [0x27] = {0x273B, 0x273A, 0x0000, 0x2700}, // ; :
    [0x28] = {0x2827, 0x2822, 0x0000, 0x2800}, // ' "
    [0x29] = {0x2960, 0x297E, 0x0000, 0x2900}, // ` ~
    [0x2B] = {0x2B5C, 0x2B7C, 0x2B1C, 0x2B00}, // \ |
    [0x2C] = {0x2C7A, 0x2C5A, 0x2C1A, 0x2C00}, // z
    [0x2D] = {0x2D78, 0x2D58, 0x2D18, 0x2D00}, // x
    [0x2E] = {0x2E63, 0x2E43, 0x2E03, 0x2E00}, // c
    [0x2F] = {0x2F76, 0x2F56, 0x2F16, 0x2F00}, // v
    [0x30] = {0x3062, 0x3042, 0x3002, 0x3000}, // b
    [0x31] = {0x316E, 0x314E, 0x310E, 0x3100}, // n
    [0x32] = {0x326D, 0x324D, 0x320D, 0x3200}, // m
    [0x33] = {0x332C, 0x333C, 0x0000, 0x3300}, // , <
    [0x34] = {0x342E, 0x343E, 0x0000, 0x3400}, // . >
    [0x35] = {0x352F, 0x353F, 0x0000, 0x3500}, // / ?
    [0x37] = {0x372A, 0x372A, 0x9600, 0x3700}, // keypad *
    [0x39] = {0x3920, 0x3920, 0x3920, 0x3920}, // Space
    [0x3B] = {0x3B00, 0x5400, 0x5E00, 0x6800}, // F1
    [0x3C] = {0x3C00, 0x5500, 0x5F00, 0x6900}, // F2
    [0x3D] = {0x3D00, 0x5600, 0x6000, 0x6A00}, // F3
    [0x3E] = {0x3E00, 0x5700, 0x6100, 0x6B00}, // F4
    [0x3F] = {0x3F00, 0x5800, 0x6200, 0x6C00}, // F5
    [0x40] = {0x4000, 0x5900, 0x6300, 0x6D00}, // F6
    [0x41] = {0x4100, 0x5A00, 0x6400, 0x6E00}, // F7
    [0x42] = {0x4200, 0x5B00, 0x6500, 0x6F00}, // F8
    [0x43] = {0x4300, 0x5C00, 0x6600, 0x7000}, // F9
    [0x44] = {0x4400, 0x5D00, 0x6700, 0x7100}, // F10
    [0x4A] = {0x4A2D, 0x4A2D, 0x8E00, 0x4A00}, // keypad -
    [0x4E] = {0x4E2B, 0x4E2B, 0x9000, 0x4E00}, // keypad +
    [0x56] = {0x565C, 0x567C, 0x0000, 0x0000}, // 102nd key
    [0x57] = {0x8500, 0x8700, 0x8900, 0x8B00}, // F11
    [0x58] = {0x8600, 0x8800, 0x8A00, 0x8C00}, // F12
};

// Keypad 47h-53h: cursor key, digit, Ctrl. Alt+digit is not supported.
static const uint16_t keypad[13][3] = {
    {0x4700, 0x4737, 0x7700}, // 7 Home
    {0x4800, 0x4838, 0x8D00}, // 8 Up
    {0x4900, 0x4939, 0x8400}, // 9 PgUp
    {0, 0, 0},                // -
    {0x4B00, 0x4B34, 0x7300}, // 4 Left
    {0x4C00, 0x4C35, 0x8F00}, // 5
    {0x4D00, 0x4D36, 0x7400}, // 6 Right
    {0, 0, 0},                // +
    {0x4F00, 0x4F31, 0x7500}, // 1 End
    {0x5000, 0x5032, 0x9100}, // 2 Down
    {0x5100, 0x5133, 0x7600}, // 3 PgDn
    {0x5200, 0x5230, 0x9200}, // 0 Ins
    {0x5300, 0x532E, 0x9300}, // . Del
};

// Keys with the E0 prefix: normal, Shift, Ctrl, Alt.
static uint16_t e0_key(unsigned sc, int col)
{
    static const struct
    {
        uint8_t sc;
        uint16_t k[4];
    } e0_keys[] = {
        {0x1C, {0xE00D, 0xE00D, 0xE00A, 0xA600}}, // keypad Enter
        {0x35, {0xE02F, 0xE02F, 0x9500, 0xA400}}, // keypad /
        {0x47, {0x47E0, 0x47E0, 0x77E0, 0x9700}}, // Home
        {0x48, {0x48E0, 0x48E0, 0x8DE0, 0x9800}}, // Up
        {0x49, {0x49E0, 0x49E0, 0x84E0, 0x9900}}, // PgUp
        {0x4B, {0x4BE0, 0x4BE0, 0x73E0, 0x9B00}}, // Left
        {0x4D, {0x4DE0, 0x4DE0, 0x74E0, 0x9D00}}, // Right
        {0x4F, {0x4FE0, 0x4FE0, 0x75E0, 0x9F00}}, // End
        {0x50, {0x50E0, 0x50E0, 0x91E0, 0xA000}}, // Down
        {0x51, {0x51E0, 0x51E0, 0x76E0, 0xA100}}, // PgDn
        {0x52, {0x52E0, 0x52E0, 0x92E0, 0xA200}}, // Ins
        {0x53, {0x53E0, 0x53E0, 0x93E0, 0xA300}}, // Del
    };
    for(unsigned i = 0; i < sizeof(e0_keys) / sizeof(e0_keys[0]); i++)
        if(e0_keys[i].sc == sc)
            return e0_keys[i].k[col];
    return 0;
}

static int is_letter(unsigned sc)
{
    return (sc >= 0x10 && sc <= 0x19) || (sc >= 0x1E && sc <= 0x26) ||
           (sc >= 0x2C && sc <= 0x32);
}

// Keyboard LEDs from the lock states.
static void set_leds(void)
{
    uint8_t f = memory[KB_FLAG];
    int leds = ((f & 0x10) ? LED_SCR : 0) | ((f & 0x20) ? LED_NUM : 0) |
               ((f & 0x40) ? LED_CAP : 0);
    ioctl(kbd_fd, KDSETLED, leds);
}

// Keyboard buffer in the BIOS data area.
static void buf_put(uint16_t key)
{
    unsigned tail = memory[BUF_TAIL];
    unsigned next = tail + 2 >= BUF_END ? BUF_START : tail + 2;
    if(next == memory[BUF_HEAD])
    {
        debug(debug_int, "rawkbd: buffer full, key %04X lost\n", key);
        return;
    }
    put16(0x400 + tail, key);
    memory[BUF_TAIL] = next;
}

static int buf_peek(void)
{
    unsigned head = memory[BUF_HEAD];
    if(head == memory[BUF_TAIL])
        return -1;
    return get16(0x400 + head);
}

static int buf_get(void)
{
    int key = buf_peek();
    if(key >= 0)
    {
        unsigned head = memory[BUF_HEAD] + 2;
        memory[BUF_HEAD] = head >= BUF_END ? BUF_START : head;
    }
    return key;
}

// Holds a modifier bit while the key is down.
static void hold(unsigned addr, uint8_t bit, int brk)
{
    if(brk)
        memory[addr] &= ~bit;
    else
        memory[addr] |= bit;
}

// Lock key (Caps, Num, Scroll): toggles on the press, not on repeats.
static void lock_key(uint8_t bit, int brk)
{
    if(brk)
        memory[KB_FLAG_1] &= ~bit;
    else if(!(memory[KB_FLAG_1] & bit))
    {
        memory[KB_FLAG_1] |= bit;
        memory[KB_FLAG] ^= bit;
        set_leds();
    }
}

// The BIOS INT 9 handler for one scan code.
static void bios_scancode(uint8_t b)
{
    if(e1_skip)
    {
        e1_skip--;
        return;
    }
    if(b == 0xE1) // Pause: E1 1D 45 E1 9D C5, ignored
    {
        e1_skip = 5;
        return;
    }
    if(b == 0xE0)
    {
        memory[KB_FLAG_3] |= 0x02;
        return;
    }
    int e0 = memory[KB_FLAG_3] & 0x02;
    memory[KB_FLAG_3] &= ~0x02;
    int brk = b & 0x80;
    unsigned sc = b & 0x7F;

    switch(sc)
    {
    case 0x2A: // left Shift
    case 0x36: // right Shift
        if(!e0) // E0 2A and E0 36 are fake shifts around the grey keys
            hold(KB_FLAG, sc == 0x2A ? 0x02 : 0x01, brk);
        return;
    case 0x1D: // Ctrl
    case 0x38: // Alt
    {
        uint8_t left = sc == 0x1D ? 0x01 : 0x02;
        uint8_t right = sc == 0x1D ? 0x04 : 0x08;
        uint8_t any = sc == 0x1D ? 0x04 : 0x08;
        if(e0)
            hold(KB_FLAG_3, right, brk);
        else
            hold(KB_FLAG_1, left, brk);
        int down = (memory[KB_FLAG_1] & left) || (memory[KB_FLAG_3] & right);
        hold(KB_FLAG, any, !down);
        return;
    }
    case 0x3A:
        lock_key(0x40, brk); // Caps Lock
        return;
    case 0x45:
        lock_key(0x20, brk); // Num Lock
        return;
    case 0x46:
        if(e0) // Ctrl+Break
        {
            if(!brk)
            {
                memory[0x471] |= 0x80;
                memory[BUF_HEAD] = memory[BUF_TAIL];
                buf_put(0x0000);
            }
        }
        else
            lock_key(0x10, brk); // Scroll Lock
        return;
    }
    if(brk)
    {
        if(sc == 0x52)
            memory[KB_FLAG_1] &= ~0x80;
        return;
    }

    uint8_t f = memory[KB_FLAG];
    int shift = f & 0x03, ctrl = f & 0x04, alt = f & 0x08;
    int col = alt ? 3 : ctrl ? 2 : shift ? 1 : 0;
    uint16_t key = 0;
    int num = 0;

    if(e0)
    {
        if(sc == 0x37 || sc >= 0x5B) // Print Screen, Windows keys
            return;
        key = e0_key(sc, col);
    }
    else if(sc >= 0x47 && sc <= 0x53 && sc != 0x4A && sc != 0x4E)
    {
        num = !(f & 0x20) != !shift; // Shift inverts Num Lock
        if(!alt)
            key = keypad[sc - 0x47][ctrl ? 2 : num ? 1 : 0];
    }
    else if(sc < 0x59)
    {
        // Caps Lock inverts Shift for the letters.
        if(col < 2 && is_letter(sc) && (f & 0x40))
            col ^= 1;
        key = keys[sc][col];
    }

    // Insert toggles its state, like the BIOS.
    if(sc == 0x52 && (e0 || !num) && !(memory[KB_FLAG_1] & 0x80))
    {
        memory[KB_FLAG_1] |= 0x80;
        memory[KB_FLAG] ^= 0x80;
    }
    if(key)
        buf_put(key);
}

// Ctrl+Alt+Del ends the emulator, whatever the program does with the
// keyboard: the kernel doesn't handle it in the raw mode.
static void check_emergency(uint8_t b)
{
    if(b == 0xE0 || b == 0xE1)
        return;
    int brk = b & 0x80;
    unsigned sc = b & 0x7F;
    if(sc == 0x1D)
        emerg_ctrl = !brk;
    else if(sc == 0x38)
        emerg_alt = !brk;
    else if(sc == 0x53 && !brk && emerg_ctrl && emerg_alt)
        print_error("keyboard: Ctrl+Alt+Del, exit.\n");
}

// Reads the scan codes waiting in the console.
static void read_tty(void)
{
    uint8_t buf[64];
    rawkbd_signal = 0;
    for(;;)
    {
        ssize_t n = read(kbd_fd, buf, sizeof(buf));
        if(n <= 0)
            break;
        for(ssize_t i = 0; i < n; i++)
        {
            debug(debug_int, "rawkbd: scan code %02X\n", buf[i]);
            check_emergency(buf[i]);
            if(((fifo_tail + 1) & 0xFF) != fifo_head)
            {
                fifo[fifo_tail] = buf[i];
                fifo_tail = (fifo_tail + 1) & 0xFF;
            }
        }
    }
}

// Gives the next scan code to the program with IRQ 1.
static void deliver(void)
{
    if(in_sync || in_flight || fifo_head == fifo_tail)
        return;
    port60 = fifo[fifo_head];
    fifo_head = (fifo_head + 1) & 0xFF;
    in_flight = 1;
    bios_pending = 1;
    stale_ticks = 0;
    cpuTriggerIRQ(1);
}

static int int9_is_bios(void)
{
    return get16(9 * 4) == BIOS_HANDLER_OFF(9) && get16(9 * 4 + 2) == BIOS_HANDLER_SEG;
}

// Handles one scan code at once, when the emulator waits for a key.
static void sync_scancode(uint8_t b)
{
    port60 = b;
    if(int9_is_bios())
        bios_scancode(b);
    else
    {
        // The INT 9 handler of the program, it reads port 60h and may
        // chain to the BIOS handler.
        in_flight = 1;
        bios_pending = 1;
        if(vm86_bios_call(9, 0, 0, 0, 0, INT9_TIMEOUT) < 0)
            debug(debug_int, "rawkbd: INT 9 handler timed out\n");
    }
    in_flight = 0;
    bios_pending = 0;
}

static void sync_keys(void)
{
    in_sync = 1;
    read_tty();
    if(in_flight)
    {
        cpuCancelIRQ(1);
        sync_scancode(port60);
    }
    while(fifo_head != fifo_tail)
    {
        uint8_t b = fifo[fifo_head];
        fifo_head = (fifo_head + 1) & 0xFF;
        sync_scancode(b);
    }
    in_sync = 0;
}

static void fatal_signal(int sig)
{
    // Give the console back, then die as usual.
    ioctl(kbd_fd, KDSKBMODE, old_kbmode);
    ioctl(kbd_fd, KDSETLED, 0xFF);
    tcsetattr(kbd_fd, TCSANOW, &old_tio);
    vga_crash();
    signal(sig, SIG_DFL);
    raise(sig);
}

static void sigio(int sig)
{
    rawkbd_signal = 1;
}

int rawkbd_active(void)
{
    return active;
}

void rawkbd_start(void)
{
    const char *env = getenv(ENV_RAWKBD);
    if(env && !strcmp(env, "0"))
        return;

    kbd_fd = open("/dev/tty", O_RDONLY | O_NOCTTY | O_NONBLOCK);
    if(kbd_fd < 0 || ioctl(kbd_fd, KDGKBMODE, &old_kbmode) < 0 ||
       tcgetattr(kbd_fd, &old_tio) < 0)
        print_error("keyboard: can't use the console keyboard: %s\n", strerror(errno));

    // Lock states from the console.
    char leds = 0;
    ioctl(kbd_fd, KDGKBLED, &leds);
    memory[KB_FLAG] = ((leds & LED_SCR) ? 0x10 : 0) | ((leds & LED_NUM) ? 0x20 : 0) |
                      ((leds & LED_CAP) ? 0x40 : 0);
    memory[KB_FLAG_1] = 0;
    memory[KB_FLAG_3] = 0x10; // 101 keys keyboard
    memory[BUF_HEAD] = memory[BUF_TAIL] = BUF_START;
    put16(0x480, BUF_START);
    put16(0x482, BUF_END);

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = fatal_signal;
    sigaction(SIGSEGV, &sa, 0);
    sigaction(SIGBUS, &sa, 0);
    sigaction(SIGILL, &sa, 0);
    sigaction(SIGFPE, &sa, 0);
    sigaction(SIGABRT, &sa, 0);
    sa.sa_handler = sigio;
    sigaction(SIGIO, &sa, 0);

    struct termios tio = old_tio;
    cfmakeraw(&tio);
    tio.c_cc[VMIN] = 0;
    tio.c_cc[VTIME] = 0;
    tcflush(kbd_fd, TCIFLUSH);
    atexit(rawkbd_stop);
    if(tcsetattr(kbd_fd, TCSANOW, &tio) < 0 || ioctl(kbd_fd, KDSKBMODE, K_RAW) < 0)
        print_error("keyboard: can't switch to raw mode: %s\n", strerror(errno));
    active = 1;
    set_leds();

    fcntl(kbd_fd, F_SETOWN, getpid());
    fcntl(kbd_fd, F_SETFL, O_NONBLOCK | O_ASYNC);
}

void rawkbd_stop(void)
{
    if(!active)
        return;
    active = 0;
    fcntl(kbd_fd, F_SETFL, O_NONBLOCK);
    ioctl(kbd_fd, KDSKBMODE, old_kbmode);
    ioctl(kbd_fd, KDSETLED, 0xFF); // the LEDs show the console state again
    tcflush(kbd_fd, TCIFLUSH);
    tcsetattr(kbd_fd, TCSANOW, &old_tio);
    close(kbd_fd);
    kbd_fd = -1;
}

void rawkbd_poll(void)
{
    read_tty();
    deliver();
}

// Timer tick: a scan code not read by the program is dropped after two
// ticks, so one IRQ 1 lost doesn't stop the keyboard.
void rawkbd_tick(void)
{
    if(in_flight && !in_sync && ++stale_ticks > 2)
        in_flight = 0;
    rawkbd_poll();
}

void rawkbd_eoi(void)
{
    if(!in_flight)
        deliver();
}

uint8_t rawkbd_read_port(unsigned port)
{
    if(port == 0x60)
    {
        in_flight = 0;
        return port60;
    }
    // 64h: output buffer full while a scan code waits.
    return in_flight ? 0x1D : 0x1C;
}

// The BIOS INT 9 handler, called by IRQ 1 or chained to by the INT 9
// handler of the program, which may have read port 60h already.
void rawkbd_bios_irq(void)
{
    if(bios_pending)
        bios_scancode(port60);
    bios_pending = 0;
    in_flight = 0;
    deliver();
}

// Key codes of the 101 keys keyboard for the old functions (INT 16h
// AH=0/1, DOS console).
static int old_key(int key)
{
    if((key & 0xFF) == 0xE0 && (key >> 8))
        return key & 0xFF00;
    if((key >> 8) == 0xE0)
        return (((key & 0xFF) == 0x2F ? 0x35 : 0x1C) << 8) | (key & 0xFF);
    return key;
}

static void throttle(void)
{
    // Like keyb.c: a program polling the keyboard in a loop sleeps.
    static int calls;
    static long last;
    struct timeval tv;
    gettimeofday(&tv, 0);
    long t = tv.tv_sec * 1000L + tv.tv_usec / 1000;
    if(t - last < 10)
    {
        if(++calls > 10)
        {
            calls = 0;
            cpu_usleep(10000);
        }
    }
    else
        calls = 0;
    last = t;
}

static int wait_key(void)
{
    for(;;)
    {
        sync_keys();
        int key = buf_get();
        if(key >= 0)
            return key;
        struct pollfd pfd = {.fd = kbd_fd, .events = POLLIN};
        // Interrupted by the timer or timed out: update the emulator.
        if(poll(&pfd, 1, 55) <= 0)
            emulator_update();
    }
}

int rawkbd_getch(int detect_brk)
{
    int key = old_key(wait_key());
    if(detect_brk && (key & 0xFF) == 3)
        raise(SIGINT);
    return key;
}

int rawkbd_kbhit(void)
{
    sync_keys();
    int key = buf_peek();
    if(key < 0)
    {
        throttle();
        return 0;
    }
    return old_key(key) ? old_key(key) : 0xFFFF;
}

void rawkbd_flush(void)
{
    sync_keys();
    memory[BUF_HEAD] = memory[BUF_TAIL];
}

void rawkbd_int16(void)
{
    unsigned ax = cpuGetAX();
    int key;
    switch(ax >> 8)
    {
    case 0x00: // GET KEY
        cpuSetAX(old_key(wait_key()));
        break;
    case 0x10: // GET ENHANCED KEY
        cpuSetAX(wait_key());
        break;
    case 0x01: // KEY AVAILABLE
    case 0x11: // ENHANCED KEY AVAILABLE
        sync_keys();
        key = buf_peek();
        if(key < 0)
        {
            throttle();
            cpuSetFlag(cpuFlag_ZF);
        }
        else
        {
            cpuSetAX((ax >> 8) == 1 ? old_key(key) : key);
            cpuClrFlag(cpuFlag_ZF);
        }
        break;
    case 0x02: // SHIFT FLAGS
        sync_keys();
        cpuSetAX((ax & 0xFF00) | memory[KB_FLAG]);
        break;
    case 0x12: // EXTENDED SHIFT FLAGS
    {
        sync_keys();
        uint8_t f1 = memory[KB_FLAG_1], f3 = memory[KB_FLAG_3];
        uint8_t ah = (f1 & 0x73) | (f3 & 0x0C) | ((f1 & 0x04) << 5);
        cpuSetAX((ah << 8) | memory[KB_FLAG]);
        break;
    }
    case 0x05: // STORE KEY
    {
        unsigned tail = memory[BUF_TAIL];
        unsigned next = tail + 2 >= BUF_END ? BUF_START : tail + 2;
        if(next == memory[BUF_HEAD])
            cpuSetAX((ax & 0xFF00) | 1);
        else
        {
            buf_put(cpuGetCX());
            cpuSetAX(ax & 0xFF00);
        }
        break;
    }
    case 0x03: // TYPEMATIC RATE
        break;
    default:
        debug(debug_int, "UNHANDLED INT 16, AX=%04x\n", ax);
    }
}
