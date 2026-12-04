/*
 * CPU backend using the Linux/i386 vm86 mode.
 *
 * This replaces the interpreter in cpu.c. The DOS program runs natively
 * on the CPU in virtual-8086 mode, the kernel returns to us only on
 * instructions it can't handle itself: INT to the BIOS segment, IN/OUT,
 * HLT, INT3/INTO, and when a signal arrives.
 *
 * Requirements:
 *  - Linux i386 kernel with CONFIG_X86_LEGACY_VM86.
 *  - The process must be able to map the page at address 0, run as root
 *    (CAP_SYS_RAWIO) or set "sysctl vm.mmap_min_addr=0".
 *
 * Memory layout:
 *  The DOS memory (1MB) is one shared anonymous object. It is mapped at
 *  linear address 0 for the vm86 mode, with its first 64KB mapped again
 *  at 1MB, so addresses above 1MB wrap like on a PC with the A20 gate
 *  disabled. The same object is mapped a second time at an address
 *  chosen by the kernel, "memory" points there, so the rest of emu2
 *  never uses a NULL pointer.
 *
 * Interrupts:
 *  All the interrupt vectors initially point to stubs in the BIOS
 *  segment, at BIOS_HANDLER_SEG:BIOS_HANDLER_OFF(n). Each stub is a HLT
 *  instruction followed by an IRET. An INT n to such a vector returns
 *  directly from vm86() as VM86_INTx, a far call or jump to the stub
 *  (e.g. a TSR chaining to the old vector) traps on the HLT. In both
 *  cases bios_routine(n) is called with the interrupt frame on the
 *  stack, as in the interpreter. Vectors changed by the program are
 *  handled by the kernel without returning to us.
 *
 * Nested BIOS calls:
 *  vm86_bios_call() runs a real mode interrupt handler (the video BIOS,
 *  see vga.c) from the emulator: "INT n; HLT" at CALL_SEG:CALL_OFF with
 *  its own stack, the HLT ends the call.
 */
#define _GNU_SOURCE

#include <errno.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#include <asm/vm86.h>

#include "dbg.h"
#include "emu.h"
#include "os.h"
#include "rawkbd.h"
#include "vga.h"

#define MEM_SIZE  0x100000 // 1MB of DOS memory
#define HMA_SIZE  0x10000  // wrapped area above 1MB
#define STUB_SIZE 2        // HLT, IRET

// Nested BIOS calls, after the stubs at F000:F000-F1FF.
#define CALL_SEG 0xF000
#define CALL_OFF 0xF200 // INT n; HLT
#define CALL_SP  0xFF00 // stack down to F000:F210

// EFLAGS bits
#define FL_CF   0x00000001
#define FL_IF   0x00000200
#define FL_TF   0x00000100
#define FL_OF   0x00000800
#define FL_DF   0x00000400
#define FL_IOPL 0x00003000
#define FL_VIF  0x00080000
#define FL_VIP  0x00100000
// Flags copied between EFLAGS and the 16-bit flags of the DOS program:
// CF, PF, AF, ZF, SF, TF, DF, OF.
#define FL_COPY 0x00000DD5

uint8_t *memory;

static struct vm86plus_struct v86;
static uint16_t irq_mask; // IRQs pending
static int in_call;       // nested BIOS call running
static int call_done;     // ... and finished

#define LO16(r)       ((r) & 0xFFFF)
#define SET_LO16(r, v) ((r) = ((r) & 0xFFFF0000) | ((v) & 0xFFFF))

static void map_memory(void)
{
    uint8_t *obj, *alias;

    // The shared object holding the DOS memory.
    obj = mmap(0, MEM_SIZE, PROT_READ | PROT_WRITE | PROT_EXEC,
               MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    if(obj == MAP_FAILED)
        print_error("vm86: can't allocate DOS memory: %s\n", strerror(errno));

    // Second mapping for the emulator, reserve the space first.
    alias = mmap(0, MEM_SIZE + HMA_SIZE, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if(alias == MAP_FAILED)
        print_error("vm86: can't allocate DOS memory: %s\n", strerror(errno));

    // mremap() with old size 0 duplicates a shared mapping.
    if(mremap(obj, 0, MEM_SIZE, MREMAP_MAYMOVE | MREMAP_FIXED, alias) == MAP_FAILED ||
       mremap(obj, 0, HMA_SIZE, MREMAP_MAYMOVE | MREMAP_FIXED, alias + MEM_SIZE) ==
           MAP_FAILED)
        print_error("vm86: can't map DOS memory: %s\n", strerror(errno));

    // The view used by the CPU in vm86 mode, at linear address 0.
    if(mremap(obj, 0, MEM_SIZE, MREMAP_MAYMOVE | MREMAP_FIXED, (void *)0) == MAP_FAILED ||
       mremap(obj, 0, HMA_SIZE, MREMAP_MAYMOVE | MREMAP_FIXED, (void *)MEM_SIZE) ==
           MAP_FAILED)
        print_error("vm86: can't map DOS memory at address 0: %s\n"
                    "vm86: run as root or set 'sysctl vm.mmap_min_addr=0'.\n",
                    strerror(errno));

    munmap(obj, MEM_SIZE);
    memory = alias;
}

// Flags as seen by the DOS program, virtual IF in the IF bit.
static uint16_t get_flags(void)
{
    uint16_t f = (v86.regs.eflags & FL_COPY) | 0x0002 | FL_IOPL;
    if(v86.regs.eflags & FL_VIF)
        f |= FL_IF;
    return f;
}

static void set_flags(uint16_t f)
{
    v86.regs.eflags &= ~(FL_COPY | FL_VIF);
    v86.regs.eflags |= f & FL_COPY;
    if(f & FL_IF)
        v86.regs.eflags |= FL_VIF;
}

static int is_stub(uint16_t seg, uint16_t off, unsigned *num)
{
    unsigned base = BIOS_HANDLER_OFF(0);
    if(seg != BIOS_HANDLER_SEG || off < base || off >= base + 256 * STUB_SIZE ||
       (off - base) % STUB_SIZE)
        return 0;
    *num = (off - base) / STUB_SIZE;
    return 1;
}

// Emulates IRET.
static void do_iret(void)
{
    cpuSetIP(cpuPopWord());
    cpuSetCS(cpuPopWord());
    set_flags(cpuPopWord());
}

// Emulates the CPU interrupt sequence: push flags and return address,
// jump to the interrupt vector.
static void do_interrupt(unsigned num)
{
    cpuPushWord(get_flags());
    cpuPushWord(cpuGetCS());
    cpuPushWord(cpuGetIP());
    cpuSetIP(get16(num * 4));
    cpuSetCS(get16(num * 4 + 2));
    v86.regs.eflags &= ~(FL_TF | FL_VIF);
}

// Calls our handler for interrupt "num" with the interrupt frame on the
// stack, then returns from it.
static void call_bios(unsigned num)
{
    uint16_t seg, off;

    debug(debug_int, "vm86: INT %02X at %04X:%04X\n", num, cpuGetCS(), cpuGetIP());
    // VGA passthrough: continue in the real video BIOS, the interrupt
    // frame is already on the stack.
    if(num == 0x10 && vga_int10(&seg, &off))
    {
        cpuSetCS(seg);
        cpuSetIP(off);
        return;
    }
    bios_routine(num);
    do_iret();
}

// Raises interrupt "num", directly calling our handler if the vector
// still points to our stub.
static void raise_int(unsigned num)
{
    unsigned stub;
    do_interrupt(num);
    if(is_stub(cpuGetCS(), cpuGetIP(), &stub) && stub == num)
        call_bios(num);
}

static void handle_irq(void)
{
    if((v86.regs.eflags & FL_VIF) && irq_mask)
    {
        unsigned irqn = __builtin_ctz(irq_mask);
        debug(debug_int, "handle irq, mask=$%04x irq=%d\n", irq_mask, irqn);
        irq_mask &= ~(1 << irqn);
        raise_int(irqn < 8 ? 8 + irqn : 0x68 + irqn);
    }
}

static unsigned in_port(unsigned port, int size)
{
    unsigned v = 0;
    for(int i = 0; i < size; i++)
        v |= read_port((port + i) & 0xFFFF) << (8 * i);
    return v;
}

static void out_port(unsigned port, unsigned v, int size)
{
    for(int i = 0; i < size; i++)
        write_port((port + i) & 0xFFFF, (v >> (8 * i)) & 0xFF);
}

static void set_acc(unsigned v, int size)
{
    if(size == 1)
        v86.regs.eax = (v86.regs.eax & 0xFFFFFF00) | (v & 0xFF);
    else if(size == 2)
        SET_LO16(v86.regs.eax, v);
    else
        v86.regs.eax = v;
}

// INS / OUTS, with optional REP prefix.
static void string_io(int out, int size, int rep, int seg)
{
    unsigned count = rep ? LO16(v86.regs.ecx) : 1;
    int step = (v86.regs.eflags & FL_DF) ? -size : size;
    unsigned port = LO16(v86.regs.edx);

    for(; count; count--)
    {
        if(out)
        {
            unsigned si = LO16(v86.regs.esi);
            unsigned v = 0;
            for(int i = 0; i < size; i++)
                v |= memory[cpuGetAddress(seg, si + i)] << (8 * i);
            out_port(port, v, size);
            SET_LO16(v86.regs.esi, si + step);
        }
        else
        {
            unsigned di = LO16(v86.regs.edi);
            unsigned v = in_port(port, size);
            for(int i = 0; i < size; i++)
                memory[cpuGetAddress(v86.regs.es, di + i)] = v >> (8 * i);
            SET_LO16(v86.regs.edi, di + step);
        }
    }
    if(rep)
        SET_LO16(v86.regs.ecx, 0);
}

// Instruction the kernel didn't handle (VM86_UNKNOWN).
static void handle_fault(void)
{
    uint16_t cs = cpuGetCS();
    uint16_t ip = cpuGetIP();
    int data32 = 0, rep = 0, seg = cpuGetDS();
    uint8_t op;
    unsigned num;

    for(;;)
    {
        op = memory[cpuGetAddress(cs, ip)];
        ip++;
        if(op == 0x66)
            data32 = 1;
        else if(op == 0x67)
            ;
        else if(op == 0xF2 || op == 0xF3)
            rep = 1;
        else if(op == 0x26)
            seg = cpuGetES();
        else if(op == 0x2E)
            seg = cs;
        else if(op == 0x36)
            seg = cpuGetSS();
        else if(op == 0x3E)
            seg = cpuGetDS();
        else if(op == 0x64)
            seg = v86.regs.fs;
        else if(op == 0x65)
            seg = v86.regs.gs;
        else
            break;
    }

    int wsize = data32 ? 4 : 2;

    switch(op)
    {
    case 0xE4: // IN AL, imm8
        set_acc(in_port(memory[cpuGetAddress(cs, ip)], 1), 1);
        ip++;
        break;
    case 0xE5: // IN AX, imm8
        set_acc(in_port(memory[cpuGetAddress(cs, ip)], wsize), wsize);
        ip++;
        break;
    case 0xE6: // OUT imm8, AL
        out_port(memory[cpuGetAddress(cs, ip)], v86.regs.eax, 1);
        ip++;
        break;
    case 0xE7: // OUT imm8, AX
        out_port(memory[cpuGetAddress(cs, ip)], v86.regs.eax, wsize);
        ip++;
        break;
    case 0xEC: // IN AL, DX
        set_acc(in_port(LO16(v86.regs.edx), 1), 1);
        break;
    case 0xED: // IN AX, DX
        set_acc(in_port(LO16(v86.regs.edx), wsize), wsize);
        break;
    case 0xEE: // OUT DX, AL
        out_port(LO16(v86.regs.edx), v86.regs.eax, 1);
        break;
    case 0xEF: // OUT DX, AX
        out_port(LO16(v86.regs.edx), v86.regs.eax, wsize);
        break;
    case 0x6C: // INSB
        string_io(0, 1, rep, seg);
        break;
    case 0x6D: // INSW
        string_io(0, wsize, rep, seg);
        break;
    case 0x6E: // OUTSB
        string_io(1, 1, rep, seg);
        break;
    case 0x6F: // OUTSW
        string_io(1, wsize, rep, seg);
        break;
    case 0xCC: // INT3
        cpuSetIP(ip);
        raise_int(3);
        return;
    case 0xCE: // INTO
        cpuSetIP(ip);
        if(v86.regs.eflags & FL_OF)
            raise_int(4);
        return;
    case 0xF4: // HLT
        if(in_call && cs == CALL_SEG && ip - 1 == CALL_OFF + 2)
        {
            // End of a nested BIOS call.
            call_done = 1;
            cpuSetIP(ip);
            return;
        }
        if(is_stub(cs, ip - 1, &num))
        {
            // Call to our interrupt handler, the frame is on the stack.
            call_bios(num);
            return;
        }
        cpuSetIP(ip);
        if(!(v86.regs.eflags & FL_VIF))
        {
            printf("HALT instruction!\n");
            exit(0);
        }
        // Wait for an interrupt.
        while(!exit_cpu && !irq_mask && !rawkbd_signal)
            pause();
        return;
    default:
        print_error("vm86: unhandled instruction %02X at %04X:%04X\n", op, cs,
                    cpuGetIP());
    }
    cpuSetIP(ip);
}

void init_cpu(void)
{
    map_memory();
    vga_probe();

    memset(&v86, 0, sizeof(v86));
    v86.regs.ds = v86.regs.es = v86.regs.ss = v86.regs.cs = 0x70;
    v86.regs.eip = 0x100;
    v86.regs.eflags = 0x0002;
    v86.cpu_type = CPU_486;

    // Interrupt handler stubs: HLT, IRET.
    for(int i = 0; i < 256; i++)
    {
        unsigned addr = cpuGetAddress(BIOS_HANDLER_SEG, BIOS_HANDLER_OFF(i));
        memory[addr] = 0xF4;
        memory[addr + 1] = 0xCF;
    }

    // Check that vm86 is available.
    if(syscall(SYS_vm86, VM86_PLUS_INSTALL_CHECK, 0) != 0)
        print_error("vm86: not available (%s), the kernel needs "
                    "CONFIG_X86_LEGACY_VM86.\n",
                    strerror(errno));
}

// Runs the program until the kernel returns to us, and handles that.
// IRQs are not raised during a nested BIOS call.
static void run_step(int nested)
{
    if(!nested)
    {
        // New scan codes of the raw keyboard (SIGIO).
        if(rawkbd_signal)
            rawkbd_poll();
        handle_irq();
    }

    // Ask the kernel to return as soon as the program enables
    // interrupts if an IRQ is pending.
    if(irq_mask && !nested)
        v86.regs.eflags |= FL_VIP;
    else
        v86.regs.eflags &= ~FL_VIP;

    long r = syscall(SYS_vm86, VM86_ENTER, &v86);
    if(r < 0)
    {
        if(errno == EINTR)
            return;
        print_error("vm86: %s%s\n", strerror(errno),
                    errno == EPERM ? ", run as root or set 'sysctl vm.mmap_min_addr=0'" : "");
    }

    switch(VM86_TYPE(r))
    {
    case VM86_SIGNAL:
    case VM86_STI:
    case VM86_PICRETURN:
        break;
    case VM86_INTx:
        raise_int(VM86_ARG(r));
        break;
    case VM86_TRAP:
        raise_int(VM86_ARG(r));
        break;
    case VM86_UNKNOWN:
        handle_fault();
        break;
    default:
        print_error("vm86: unexpected return %lx\n", r);
    }
}

void execute(void)
{
    while(!exit_cpu)
        run_step(0);
}

static long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000L + ts.tv_nsec / 1000000;
}

int vm86_bios_call(unsigned num, unsigned ax, unsigned bx, unsigned cx, unsigned dx,
                   int timeout_ms)
{
    if(in_call)
        return -1;

    struct vm86plus_struct saved = v86;
    unsigned addr = cpuGetAddress(CALL_SEG, CALL_OFF);
    memory[addr] = 0xCD; // INT num
    memory[addr + 1] = num;
    memory[addr + 2] = 0xF4; // HLT

    SET_LO16(v86.regs.eax, ax);
    SET_LO16(v86.regs.ebx, bx);
    SET_LO16(v86.regs.ecx, cx);
    SET_LO16(v86.regs.edx, dx);
    v86.regs.cs = v86.regs.ss = CALL_SEG;
    v86.regs.eip = CALL_OFF;
    v86.regs.esp = CALL_SP;
    v86.regs.eflags = 0x0002 | FL_VIF;

    // SIGALRM (the emulator timer) brings us back regularly, even if
    // the BIOS loops.
    long end = now_ms() + timeout_ms;
    in_call = 1;
    call_done = 0;
    while(!call_done && now_ms() < end)
        run_step(1);
    in_call = 0;

    int ret = call_done ? (int)LO16(v86.regs.eax) : -1;
    if(!call_done)
        debug(debug_int, "vm86: BIOS call INT %02X AX=%04X timed out\n", num, ax);
    v86 = saved;
    return ret;
}

void cpu_usleep(int us)
{
    usleep(us);
}

// Set CPU registers from outside
void cpuSetAL(unsigned v) { v86.regs.eax = (v86.regs.eax & 0xFFFFFF00) | (v & 0xFF); }
void cpuSetAX(unsigned v) { SET_LO16(v86.regs.eax, v); }
void cpuSetCX(unsigned v) { SET_LO16(v86.regs.ecx, v); }
void cpuSetDX(unsigned v) { SET_LO16(v86.regs.edx, v); }
void cpuSetBX(unsigned v) { SET_LO16(v86.regs.ebx, v); }
void cpuSetSP(unsigned v) { SET_LO16(v86.regs.esp, v); }
void cpuSetBP(unsigned v) { SET_LO16(v86.regs.ebp, v); }
void cpuSetSI(unsigned v) { SET_LO16(v86.regs.esi, v); }
void cpuSetDI(unsigned v) { SET_LO16(v86.regs.edi, v); }
void cpuSetES(unsigned v) { v86.regs.es = v; }
void cpuSetCS(unsigned v) { v86.regs.cs = v; }
void cpuSetSS(unsigned v) { v86.regs.ss = v; }
void cpuSetDS(unsigned v) { v86.regs.ds = v; }
void cpuSetIP(unsigned v) { v86.regs.eip = v & 0xFFFF; }

// Get CPU registers from outside
unsigned cpuGetAX(void) { return LO16(v86.regs.eax); }
unsigned cpuGetCX(void) { return LO16(v86.regs.ecx); }
unsigned cpuGetDX(void) { return LO16(v86.regs.edx); }
unsigned cpuGetBX(void) { return LO16(v86.regs.ebx); }
unsigned cpuGetSP(void) { return LO16(v86.regs.esp); }
unsigned cpuGetBP(void) { return LO16(v86.regs.ebp); }
unsigned cpuGetSI(void) { return LO16(v86.regs.esi); }
unsigned cpuGetDI(void) { return LO16(v86.regs.edi); }
unsigned cpuGetES(void) { return v86.regs.es; }
unsigned cpuGetCS(void) { return v86.regs.cs; }
unsigned cpuGetSS(void) { return v86.regs.ss; }
unsigned cpuGetDS(void) { return v86.regs.ds; }
unsigned cpuGetIP(void) { return LO16(v86.regs.eip); }

// Address of flags in stack when in interrupt handler
static uint8_t *flagAddr(void)
{
    return memory + (0xFFFFF & (4 + cpuGetSS() * 16 + cpuGetSP()));
}

// Set flags in the stack
void cpuSetFlag(enum cpuFlags flag)
{
    uint8_t *f = flagAddr();
    f[0] |= flag;
    f[1] |= (flag >> 8);
}

// Clear flags in the stack
void cpuClrFlag(enum cpuFlags flag)
{
    uint8_t *f = flagAddr();
    f[0] &= ~flag;
    f[1] &= ((~flag) >> 8);
}

void cpuSetStartupFlag(enum cpuFlags flag)
{
    set_flags(get_flags() | flag);
}

void cpuClrStartupFlag(enum cpuFlags flag)
{
    set_flags(get_flags() & ~flag);
}

int cpuGetAddress(uint16_t segment, uint16_t offset)
{
    return 0xFFFFF & (segment * 16 + offset);
}

int cpuGetAddrDS(uint16_t offset)
{
    return cpuGetAddress(cpuGetDS(), offset);
}

int cpuGetAddrES(uint16_t offset)
{
    return cpuGetAddress(cpuGetES(), offset);
}

uint16_t cpuGetStack(uint16_t disp)
{
    return get16(cpuGetAddress(cpuGetSS(), cpuGetSP() + disp));
}

void cpuCancelIRQ(int num)
{
    irq_mask &= ~(1 << num);
}

void cpuTriggerIRQ(int num)
{
    irq_mask |= (1 << num);
}
