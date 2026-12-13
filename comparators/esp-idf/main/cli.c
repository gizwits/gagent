#include <stdlib.h>

#include "cli.h"
#include "clock.h"
#include "driver/uart.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "soc/uart_pins.h"

#if CONFIG_GAGENTS_WORKLOAD_CONCURRENT
#include "beat.h"
#endif

#if CONFIG_GAGENTS_CLI_DIAGNOSTICS
#include <inttypes.h>
#include <stdio.h>
#include "esp_heap_caps.h"
#endif

enum { RX_BUFFER_BYTES = 256, TX_BUFFER_BYTES = 0, CLI_STACK_BYTES = 2048, CLI_PRIORITY = 1 };
_Static_assert(configTICK_RATE_HZ == 1000, "CLI uptime uses millisecond FreeRTOS ticks");
static StackType_t cli_stack[CLI_STACK_BYTES / sizeof(StackType_t)];
static StaticTask_t cli_task_storage;

static void write_uart(const char *bytes, size_t length)
{
    // The driver holds its TX mutex over the entire call, including FIFO waits.
    if (uart_write_bytes(UART_NUM_0, bytes, length) != (int)length) {
        abort();
    }
}

#if CONFIG_GAGENTS_WORKLOAD_CONCURRENT
enum { BEAT_STACK_BYTES = 2048, BEAT_PRIORITY = 2 };
static StackType_t stack_a[BEAT_STACK_BYTES / sizeof(StackType_t)];
static StackType_t stack_b[BEAT_STACK_BYTES / sizeof(StackType_t)];
static StaticTask_t task_a, task_b;
static struct beat beat_a = { .period = BEAT_A_MS, .lane = 'A' };
static struct beat beat_b = { .period = BEAT_B_MS, .lane = 'B' };

static void run_beat(void *argument)
{
    struct beat *beat = argument;
    for (;;) {
        TickType_t boundary = beat->boundary;
        xTaskDelayUntil(&boundary, beat->period);
        beat_emit(beat, xTaskGetTickCount(), write_uart);
    }
}
#endif

#if CONFIG_GAGENTS_CLI_DIAGNOSTICS
static uint32_t main_heap_free(void)
{
    const uint32_t caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    return heap_caps_get_free_size(caps) - heap_caps_get_free_size(caps | MALLOC_CAP_RTCRAM);
}

static void report_heap(int32_t install_bytes)
{
    const uint32_t caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    const size_t total = heap_caps_get_total_size(caps) -
                         heap_caps_get_total_size(caps | MALLOC_CAP_RTCRAM);
    const size_t free_bytes = main_heap_free();
    char line[128];
    const int length = snprintf(line, sizeof(line),
        "DIAG_HEAP main_total_bytes=%zu main_free_bytes=%zu main_used_bytes=%zu uart_install_bytes=%" PRId32 "\r\n",
        total, free_bytes, total - free_bytes, install_bytes);
    if (length > 0 && (size_t)length < sizeof(line)) {
        write_uart(line, (size_t)length);
    }
}
#endif

static void run_cli(void *argument)
{
    (void)argument;
    const uart_config_t config = {
        .baud_rate = CONFIG_ESP_CONSOLE_UART_BAUDRATE,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };

    // Let app_main return and its final startup log drain before announcing ready.
    vTaskDelay(1);
    ESP_ERROR_CHECK(uart_wait_tx_idle_polling(UART_NUM_0));
    ESP_ERROR_CHECK(uart_param_config(UART_NUM_0, &config));
    ESP_ERROR_CHECK(uart_set_pin(UART_NUM_0, U0TXD_GPIO_NUM, U0RXD_GPIO_NUM,
                                 UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE));
#if CONFIG_GAGENTS_CLI_DIAGNOSTICS
    const uint32_t before_install = main_heap_free();
#endif
    ESP_ERROR_CHECK(uart_driver_install(UART_NUM_0, RX_BUFFER_BYTES, TX_BUFFER_BYTES, 0, NULL, 0));
#if CONFIG_GAGENTS_CLI_DIAGNOSTICS
    const int32_t install_bytes = (int32_t)before_install - (int32_t)main_heap_free();
#endif

    struct cli cli;
    struct cli_clock clock = { .boundary = xTaskGetTickCount() };
    cli_start(&cli, write_uart);
#if CONFIG_GAGENTS_WORKLOAD_CONCURRENT
    clock.boundary = xTaskGetTickCount();
    beat_a.boundary = clock.boundary;
    beat_b.boundary = clock.boundary;
    if (!xTaskCreateStatic(run_beat, "tick-a", sizeof(stack_a), &beat_a, BEAT_PRIORITY,
                           stack_a, &task_a) ||
        !xTaskCreateStatic(run_beat, "tick-b", sizeof(stack_b), &beat_b, BEAT_PRIORITY,
                           stack_b, &task_b)) {
        abort();
    }
#endif
#if CONFIG_GAGENTS_CLI_DIAGNOSTICS
    vTaskDelay(pdMS_TO_TICKS(100));
    report_heap(install_bytes);
#endif
    for (;;) {
#if CONFIG_GAGENTS_WORKLOAD_CONCURRENT
        uint8_t bytes[CLI_RX_BATCH];
        int received = uart_read_bytes(UART_NUM_0, bytes, 1, pdMS_TO_TICKS(1000));
        if (received == 1) {
            const int queued = uart_read_bytes(UART_NUM_0, bytes + 1, sizeof(bytes) - 1, 0);
            if (queued > 0) {
                received += queued;
            }
        }
        const uint64_t uptime = cli_clock_sample(&clock, xTaskGetTickCount(), 1);
        for (int i = 0; i < received; ++i) {
            cli_receive(&cli, bytes[i], uptime);
        }
#else
        uint8_t byte;
        // Wake periodically to observe the tick count even with an idle UART.
        const int received = uart_read_bytes(UART_NUM_0, &byte, sizeof(byte), pdMS_TO_TICKS(1000));
        const uint64_t uptime = cli_clock_sample(&clock, xTaskGetTickCount(), 1);
        if (received == 1) {
            cli_receive(&cli, byte, uptime);
        }
#endif
    }
}

void app_main(void)
{
    if (!xTaskCreateStatic(run_cli, "cli", sizeof(cli_stack), NULL, CLI_PRIORITY,
                           cli_stack, &cli_task_storage)) {
        abort();
    }
}
