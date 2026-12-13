#ifndef GAGENTS_NIMBLE_LOG_H
#define GAGENTS_NIMBLE_LOG_H

#include "runtime.h"

#define ESP_LOGE(tag, ...) do { ets_printf("%s: ", (tag)); ets_printf(__VA_ARGS__); } while (0)
#define ESP_LOGW(tag, ...) ESP_LOGE(tag, __VA_ARGS__)
#define ESP_LOGI(tag, ...) ((void)(tag))
#define ESP_LOGD(tag, ...) ((void)(tag))

#endif
