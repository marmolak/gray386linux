#pragma once

#include <stdint.h>

// BIOS TIMER code
void update_timer(void);
uint32_t get_bios_timer(void);
void intr1A(void);
uint8_t port_timer_read(uint16_t port);
void port_timer_write(uint16_t port, uint8_t val);

// IRQ 0 at the rate of the PIT channel 0, see timer.c.
unsigned timer_irq0_ticks(void);
void timer_irq0_backlog(unsigned n);
void timer_eoi(void);
int timer_slow_tick(void);
