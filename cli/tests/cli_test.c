#include "beat.h"
#include "cli.h"
#include "clock.h"

#include <assert.h>
#include <string.h>

static char output[128];
static size_t used;
static size_t writes;

static void capture(const char *bytes, size_t length)
{
    assert(length <= sizeof(output) - used);
    memcpy(output + used, bytes, length);
    used += length;
    ++writes;
}

static void expect(const char *text)
{
    assert(strlen(text) == used);
    assert(memcmp(output, text, used) == 0);
    used = 0;
    writes = 0;
}

static void send(struct cli *cli, const char *text, uint64_t uptime)
{
    while (*text) {
        cli_receive(cli, (uint8_t)*text++, uptime);
    }
}

static void test_clock(void)
{
    const uint32_t start = UINT32_MAX - 100;
    struct cli_clock clock = {.boundary = start};
    assert(cli_clock_sample(&clock, start + 100u, 16000) == 0);
    assert(cli_clock_sample(&clock, start + 15999u, 16000) == 0);
    assert(cli_clock_sample(&clock, start + 16000u, 16000) == 1);
    assert(cli_clock_sample(&clock, start + 47999u, 16000) == 2);
    assert(cli_clock_sample(&clock, start + 48000u, 16000) == 3);

    // A whole cycle spread across ordinary observations keeps the fraction.
    const uint32_t before_second_wrap = start + 48000u + (UINT32_MAX - 32000u);
    assert(cli_clock_sample(&clock, before_second_wrap, 16000) == 268436);
    assert(cli_clock_sample(&clock, before_second_wrap + 24705u, 16000) == 268438);

    struct cli_clock c2 = {.boundary = start};
    assert(cli_clock_sample(&c2, start + 10399u, 10400) == 0);
    assert(cli_clock_sample(&c2, start + 10400u, 10400) == 1);
    assert(cli_clock_sample(&c2, start + 10400000u, 10400) == 1000);

    struct cli_clock rtos = {.boundary = UINT32_MAX - 1u};
    assert(cli_clock_sample(&rtos, UINT32_MAX, 1) == 1);
    assert(cli_clock_sample(&rtos, 0, 1) == 2);
    assert(cli_clock_sample(&rtos, 1000, 1) == 1002);
}

static void test_beat(void)
{
    const uint32_t ready = UINT32_MAX - 100;
    struct beat a = { ready, 0, BEAT_A_MS, 'A' };
    struct beat b = { ready, 0, BEAT_B_MS, 'B' };
    beat_emit(&a, ready + 249u, capture);
    expect("");
    beat_emit(&a, ready + 250u, capture);
    expect("tick A 00000001\r\n");
    beat_emit(&a, ready + 1001u, capture);
    beat_emit(&b, ready + 1001u, capture);
    expect("tick A 00000004\r\ntick B 00000001\r\n");
    beat_emit(&a, ready + 1249u, capture);
    expect("");
    a.sequence = UINT32_MAX;
    beat_emit(&a, ready + 1250u, capture);
    expect("tick A 00000000\r\n");
}

int main(void)
{
    struct cli cli;
    cli_start(&cli, capture);
    expect("ready\r\n");
    send(&cli, "echo  text\t \r", 0);
    expect("OK  text\t \r\n");
    send(&cli, "\nuptime\r\n", 0);
    assert(writes == 1);
    expect("OK uptime_ms=0\r\n");
    send(&cli, "uptime\n", UINT32_MAX + UINT64_C(1));
    expect("OK uptime_ms=4294967296\r\n");
    send(&cli, "uptime\n", UINT64_MAX);
    expect("OK uptime_ms=18446744073709551615\r\n");
    send(&cli, "echo ", 0);
    for (size_t i = 0; i < 8192; ++i) {
        cli_receive(&cli, 'x', 0);
    }
    expect("");
    send(&cli, "\r\necho recovered\n", 0);
    expect("ERR line-too-long\r\nOK recovered\r\n");
    send(&cli, "echo ", 0);
    cli_receive(&cli, 0, 0);
    send(&cli, "\n\recho\necho  \n", 0);
    expect("ERR invalid-ascii\r\nERR unknown-command\r\nERR arguments\r\nOK  \r\n");
    test_clock();
    test_beat();
    return 0;
}
