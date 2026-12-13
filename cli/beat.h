#ifndef GAGENTS_BEAT_H
#define GAGENTS_BEAT_H

#include <stddef.h>
#include <stdint.h>

enum { BEAT_A_MS = 250, BEAT_B_MS = 1000, CLI_RX_BATCH = 32 };

struct beat {
    uint32_t boundary;
    uint32_t sequence;
    uint32_t period;
    char lane;
};

// Sample at least once per low-word counter cycle. If multiple releases are
// due, emit only the newest one and leave their sequence gap on the wire.
static inline void beat_emit(struct beat *beat, uint32_t now,
                             void (*write)(const char *, size_t))
{
    const uint32_t releases = (now - beat->boundary) / beat->period;
    if (!releases) {
        return;
    }
    beat->boundary += releases * beat->period;
    beat->sequence += releases;

    char line[17];
    line[0] = 't';
    line[1] = 'i';
    line[2] = 'c';
    line[3] = 'k';
    line[4] = ' ';
    line[5] = beat->lane;
    line[6] = ' ';
    uint32_t sequence = beat->sequence;
    for (size_t i = 15; i > 7;) {
        const unsigned digit = sequence & 0xf;
        line[--i] = (char)(digit < 10 ? '0' + digit : 'A' + digit - 10);
        sequence >>= 4;
    }
    line[15] = '\r';
    line[16] = '\n';
    write(line, sizeof(line));
}

#endif
