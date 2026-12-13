#include "kernel.h"
#include "platform.h"

static KERNEL_TASK_STACK unsigned char stack_a[1024];
static KERNEL_TASK_STACK unsigned char stack_b[1024];
static uint64_t ready_at;

static void tick_a(void)
{
    uint64_t deadline = ready_at;
    for (;;) {
        deadline += 250u * PLATFORM_TICKS_PER_MS;
        kernel_sleep_until(deadline);
        uart_write("tick A\r\n");
    }
}

static void tick_b(void)
{
    uint64_t deadline = ready_at;
    for (;;) {
        deadline += 1000u * PLATFORM_TICKS_PER_MS;
        kernel_sleep_until(deadline);
        uart_write("tick B\r\n");
    }
}

void app_init(void)
{
    kernel_task_create(tick_a, stack_a, sizeof(stack_a));
    kernel_task_create(tick_b, stack_b, sizeof(stack_b));
    uart_write("ready\r\n");
    ready_at = kernel_now_ticks();
}
