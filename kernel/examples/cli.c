#include "cli.h"
#include "cli_uart.h"
#include "clock.h"
#include "kernel.h"
#include "platform.h"
#ifdef APP_CONCURRENT
#include "beat.h"

static KERNEL_TASK_STACK unsigned char stack_a[1024];
static KERNEL_TASK_STACK unsigned char stack_b[1024];
static uint32_t ready_at;

static void run_beat(uint32_t period_ms, char lane)
{
    struct beat beat = { ready_at, 0, period_ms * PLATFORM_TICKS_PER_MS, lane };
    for (;;) {
        const uint64_t now = kernel_now_ticks();
        const uint32_t elapsed = (uint32_t)now - beat.boundary;
        if (elapsed < beat.period) {
            kernel_sleep_until(now + (beat.period - elapsed));
        }
        beat_emit(&beat, (uint32_t)kernel_now_ticks(), cli_uart_write);
    }
}

static void tick_a(void)
{
    run_beat(BEAT_A_MS, 'A');
}

static void tick_b(void)
{
    run_beat(BEAT_B_MS, 'B');
}
#endif

static KERNEL_TASK_STACK unsigned char cli_stack[1024];

static void run_cli(void)
{
    cli_uart_init();
    struct cli cli;
    struct cli_clock clock = { .boundary = systimer_ticks() };
    cli_start(&cli, cli_uart_write);
#ifdef APP_CONCURRENT
    ready_at = systimer_ticks();
    clock.boundary = ready_at;
    unsigned processed = 0;
#endif
    for (;;) {
        uint64_t uptime = cli_clock_sample(&clock, systimer_ticks(), PLATFORM_TICKS_PER_MS);
        int byte = cli_uart_read();
        if (byte >= 0) {
            cli_receive(&cli, (uint8_t)byte, uptime);
#ifdef APP_CONCURRENT
            if (++processed == CLI_RX_BATCH) {
                processed = 0;
                kernel_sleep_until(kernel_now_ticks());
            }
#endif
        } else {
#ifdef APP_CONCURRENT
            processed = 0;
#endif
            kernel_sleep_ms(1);
        }
    }
}

void app_init(void)
{
    kernel_task_create(run_cli, cli_stack, sizeof(cli_stack));
#ifdef APP_CONCURRENT
    kernel_task_create(tick_a, stack_a, sizeof(stack_a));
    kernel_task_create(tick_b, stack_b, sizeof(stack_b));
#endif
}
