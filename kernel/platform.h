#ifndef GAGENTS_KERNEL_PLATFORM_H
#define GAGENTS_KERNEL_PLATFORM_H

#include <stdint.h>
#include "timer_config.h"

#define PLATFORM_TICKS_PER_MS (SOC_TIMER_HZ / UINT32_C(1000))
#define PLATFORM_TIMER_BITS SOC_TIMER_BITS

void platform_init(void);
uint64_t platform_now_ticks(void);

// The I2C driver uses the low word of the same timer.
uint32_t systimer_ticks(void);

// Accepts a string literal from the boot image or a string stored in DRAM.
void uart_write(const char *text);

#endif
