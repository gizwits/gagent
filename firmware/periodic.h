#ifndef GAGENTS_PERIODIC_H
#define GAGENTS_PERIODIC_H

#include <stdint.h>

static inline _Noreturn void periodic_run(uint32_t (*read_ticks)(void),
                                         void (*write_line)(const char *),
                                         uint32_t ticks_per_second)
{
    const uint32_t period_a = ticks_per_second / 4;
    const uint32_t period_b = ticks_per_second;

    write_line("ready\r\n");
    uint32_t last_a = read_ticks();
    uint32_t last_b = last_a;

    // Advance each release on its own time grid. Unsigned subtraction handles wrap.
    for (;;) {
        const uint32_t now = read_ticks();
        if (now - last_a >= period_a) {
            last_a += period_a;
            write_line("tick A\r\n");
        }
        if (now - last_b >= period_b) {
            last_b += period_b;
            write_line("tick B\r\n");
        }
    }
}

#endif
