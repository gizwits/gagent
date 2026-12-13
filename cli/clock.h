#ifndef GAGENTS_CLI_CLOCK_H
#define GAGENTS_CLI_CLOCK_H

#include <stdint.h>

struct cli_clock {
    uint64_t ms;
    uint32_t boundary;
};

// Call at least once per low-word cycle. Keep partial milliseconds in the
// modular tick difference so sampling frequency does not affect uptime.
static inline uint64_t cli_clock_sample(struct cli_clock *clock, uint32_t now,
                                        uint32_t ticks_per_ms)
{
    const uint32_t elapsed = (now - clock->boundary) / ticks_per_ms;
    clock->boundary += elapsed * ticks_per_ms;
    clock->ms += elapsed;
    return clock->ms;
}

#endif
