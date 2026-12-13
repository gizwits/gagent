#include "kernel.h"
#include "platform.h"

static KERNEL_TASK_STACK unsigned char hello_stack[1024];

static void hello(void)
{
    uint64_t deadline = kernel_now_ticks();
    for (;;) {
        uart_write("hello world\r\n");
        deadline += 1000u * PLATFORM_TICKS_PER_MS;
        kernel_sleep_until(deadline);
    }
}

void app_init(void)
{
    kernel_task_create(hello, hello_stack, sizeof(hello_stack));
}
