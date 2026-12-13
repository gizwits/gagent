#ifndef GAGENTS_WIFI_EVENT_ABI_H
#define GAGENTS_WIFI_EVENT_ABI_H

#include "esp_event_base.h"

#ifdef GAGENTS_WIFI_SOFTAP
#include "esp_err.h"
#include <stddef.h>

esp_err_t esp_event_post(esp_event_base_t base, int32_t id, const void *data, size_t size,
                         uint32_t ticks);
#endif

#endif
