#include <stdio.h>
#include <stdlib.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

enum { TASK_STACK_BYTES = 2048 };

struct periodic_output {
    const char *line;
    TickType_t period;
};

static struct periodic_output output_a = {"tick A", pdMS_TO_TICKS(250)};
static struct periodic_output output_b = {"tick B", pdMS_TO_TICKS(1000)};
static _Alignas(portBYTE_ALIGNMENT) StackType_t stack_a[TASK_STACK_BYTES];
static _Alignas(portBYTE_ALIGNMENT) StackType_t stack_b[TASK_STACK_BYTES];
static StaticTask_t task_storage_a;
static StaticTask_t task_storage_b;
static TickType_t ready_tick;

static void periodic_task(void *argument)
{
    const struct periodic_output *output = argument;
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    TickType_t release = ready_tick;
    for (;;) {
        vTaskDelayUntil(&release, output->period);
        puts(output->line);
    }
}

void app_main(void)
{
    TaskHandle_t task_a = xTaskCreateStatic(periodic_task, "tick_a", sizeof(stack_a),
                                            &output_a, 1, stack_a, &task_storage_a);
    TaskHandle_t task_b = xTaskCreateStatic(periodic_task, "tick_b", sizeof(stack_b),
                                            &output_b, 1, stack_b, &task_storage_b);
    if (task_a == NULL || task_b == NULL) {
        abort();
    }

    puts("ready");
    ready_tick = xTaskGetTickCount();
    xTaskNotifyGive(task_a);
    xTaskNotifyGive(task_b);
}
