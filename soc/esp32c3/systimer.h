#ifndef GAGENTS_SYSTIMER_H
#define GAGENTS_SYSTIMER_H

#include <stdint.h>

// Low 32 bits of the running 16 MHz system timer.
uint32_t systimer_ticks(void);

#endif
