#include "cli.h"
#include "cli_uart.h"
#include "clock.h"
#ifdef APP_CONCURRENT
#include "beat.h"
#endif

static uint32_t ticks(void)
{
    systimer_snapshot();
    return REG32(SYSTIMER_UNIT0_VALUE_LOW);
}

_Noreturn void firmware_main(void)
{
    stop_boot_watchdogs();
    systimer_init();
    cli_uart_init();

    struct cli cli;
    struct cli_clock clock = { .boundary = ticks() };
    cli_start(&cli, cli_uart_write);
#ifdef APP_CONCURRENT
    const uint32_t ready = ticks();
    clock.boundary = ready;
    struct beat a = { ready, 0, BEAT_A_MS * (SOC_TIMER_HZ / 1000u), 'A' };
    struct beat b = { ready, 0, BEAT_B_MS * (SOC_TIMER_HZ / 1000u), 'B' };
    for (;;) {
        const uint32_t now = ticks();
        const uint64_t uptime = cli_clock_sample(&clock, now, SOC_TIMER_HZ / 1000u);
        beat_emit(&a, now, cli_uart_write);
        beat_emit(&b, now, cli_uart_write);
        for (unsigned i = 0; i < CLI_RX_BATCH; ++i) {
            const int byte = cli_uart_read();
            if (byte < 0) {
                break;
            }
            cli_receive(&cli, (uint8_t)byte, uptime);
        }
    }
#else
    for (;;) {
        uint64_t uptime = cli_clock_sample(&clock, ticks(), SOC_TIMER_HZ / 1000u);
        int byte = cli_uart_read();
        if (byte >= 0) {
            cli_receive(&cli, (uint8_t)byte, uptime);
        }
    }
#endif
}
