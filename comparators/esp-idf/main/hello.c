#include <stdio.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

void app_main(void)
{
    TickType_t release = xTaskGetTickCount();
    for (;;) {
        puts("hello world");
        vTaskDelayUntil(&release, pdMS_TO_TICKS(1000));
    }
}
