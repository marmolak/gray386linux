#pragma once

#include <stdint.h>

// VGA passthrough for the vm86 backend (EMU2_VGA=1), see vga.c.

// Returns 1 if the DOS program runs with the real VGA card.
int vga_active(void);

// Called from init_cpu() after the DOS memory is mapped: reads the real
// BIOS data, maps the video memory and allows the VGA ports.
void vga_probe(void);

// End of the DOS memory (segment), below the BIOS extended data area.
uint16_t vga_mem_top(void);

// Called instead of video_init_mem(): hands the screen to the program.
void vga_start(void);

// Real interrupt 10h vector, returns 0 if VGA passthrough is off.
int vga_int10(uint16_t *seg, uint16_t *off);

// Gives the console back from a fatal signal handler.
void vga_crash(void);

// DOS console output through the video BIOS.
void vga_putch(uint8_t ch);
unsigned vga_get_col(void);

// Calls the real mode interrupt "num" from the emulator (vm86.c),
// returns the resulting AX or -1 on a timeout.
int vm86_bios_call(unsigned num, unsigned ax, unsigned bx, unsigned cx, unsigned dx,
                   int timeout_ms);
