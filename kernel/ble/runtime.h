#ifndef GAGENTS_BLE_RUNTIME_H
#define GAGENTS_BLE_RUNTIME_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

void ble_controller_task(void);
uint32_t radio_heap_free(size_t *largest);
bool ble_wait(uint64_t start, uint32_t timeout_ms);
_Noreturn void ble_fail(const char *reason);
#ifdef GAGENTS_BLE_DIAG
void ble_report_free_ram(void);
#endif

extern int ets_printf(const char *format, ...);
extern void ets_delay_us(uint32_t us);

#endif
