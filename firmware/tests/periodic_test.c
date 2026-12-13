#include "../periodic.h"

#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { TICKS_PER_MS = 16000 };

static const uint32_t elapsed_ticks[] = {
    0,
    250 * TICKS_PER_MS - 1,
    250 * TICKS_PER_MS,
    501 * TICKS_PER_MS,
    750 * TICKS_PER_MS,
    1000 * TICKS_PER_MS - 1,
    1000 * TICKS_PER_MS,
    1250 * TICKS_PER_MS,
    1500 * TICKS_PER_MS,
    1750 * TICKS_PER_MS,
    2000 * TICKS_PER_MS - 1,
    2000 * TICKS_PER_MS,
};

static const struct {
    size_t samples_read;
    const char *line;
} expected[] = {
    {0, "ready\r\n"},
    {3, "tick A\r\n"},
    {4, "tick A\r\n"},
    {5, "tick A\r\n"},
    {7, "tick A\r\n"},
    {7, "tick B\r\n"},
    {8, "tick A\r\n"},
    {9, "tick A\r\n"},
    {10, "tick A\r\n"},
    {12, "tick A\r\n"},
    {12, "tick B\r\n"},
};

static uint32_t origin;
static size_t samples_read;
static size_t lines_written;
static jmp_buf samples_exhausted;

static uint32_t read_stub_timer(void)
{
    if (samples_read == sizeof elapsed_ticks / sizeof elapsed_ticks[0]) {
        longjmp(samples_exhausted, 1);
    }
    return origin + elapsed_ticks[samples_read++];
}

static void check_stub_uart(const char *line)
{
    if (lines_written == sizeof expected / sizeof expected[0]
        || samples_read != expected[lines_written].samples_read
        || strcmp(line, expected[lines_written].line) != 0) {
        fprintf(stderr, "Unexpected line %zu after %zu timer reads: %s",
                lines_written + 1, samples_read, line);
        exit(EXIT_FAILURE);
    }
    ++lines_written;
}

static void check_schedule(uint32_t start)
{
    origin = start;
    samples_read = 0;
    lines_written = 0;
    if (setjmp(samples_exhausted) == 0) {
        periodic_run(read_stub_timer, check_stub_uart, 1000 * TICKS_PER_MS);
    }
    if (lines_written != sizeof expected / sizeof expected[0]) {
        fprintf(stderr, "Missing output after %zu lines\n", lines_written);
        exit(EXIT_FAILURE);
    }
}

int main(void)
{
    check_schedule(0);
    check_schedule(UINT32_MAX - 125 * TICKS_PER_MS);
    puts("Periodic UART schedule passed with normal and wrapping timer values");
    return EXIT_SUCCESS;
}
