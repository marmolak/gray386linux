#pragma once

#include <signal.h>
#include <stdint.h>

// Raw keyboard of the Linux console for the vm86 backend, see rawkbd.c.

// Set by SIGIO when the console has new scan codes.
extern volatile sig_atomic_t rawkbd_signal;

// Returns 1 if the keyboard runs in the raw mode.
int rawkbd_active(void);

// Called from vga_start(): switches the console keyboard to raw scan
// codes, unless EMU2_RAWKBD=0. rawkbd_stop() puts it back.
void rawkbd_start(void);
void rawkbd_stop(void);

// Reads the new scan codes and raises IRQ 1 (vm86.c, timer).
void rawkbd_poll(void);
void rawkbd_tick(void);

// Keyboard functions of keyb.c in the raw mode.
int rawkbd_getch(int detect_brk);
int rawkbd_kbhit(void);
void rawkbd_flush(void);
void rawkbd_int16(void);
void rawkbd_bios_irq(void);
uint8_t rawkbd_read_port(unsigned port);

// End of interrupt written to the PIC (port 20h).
void rawkbd_eoi(void);

// vm86.c: drops a pending IRQ.
void cpuCancelIRQ(int num);
