#ifndef GAGENTS_WIFI_FREERTOS_HEADER_COMPAT_H
#define GAGENTS_WIFI_FREERTOS_HEADER_COMPAT_H

// The fixed ESP Wi-Fi headers include this file unconditionally.
// No FreeRTOS declarations, objects or scheduler are needed for this build.
#include "kernel.h"
#define vTaskDelay kernel_sleep_ms
#define portTICK_PERIOD_MS 1

#endif
