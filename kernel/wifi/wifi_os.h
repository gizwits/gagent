#ifndef GAGENTS_WIFI_OS_H
#define GAGENTS_WIFI_OS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define WIFI_WAIT_FOREVER UINT32_MAX

void wifi_time_init(void);
int64_t wifi_time_us(void);
uint32_t wifi_time_ms(void);
uint32_t wifi_random(void);
int wifi_random_bytes(uint8_t *bytes, size_t length);

void *wifi_queue_create(uint32_t length, uint32_t item_size);
int32_t wifi_queue_send(void *queue, void *item, uint32_t timeout_ms);
int32_t wifi_queue_recv(void *queue, void *item, uint32_t timeout_ms);
void *wifi_sem_create(uint32_t max, uint32_t initial);
int32_t wifi_sem_give(void *sem);
int32_t wifi_sem_take(void *sem, uint32_t timeout_ms);

void wifi_radio_init(void);
#ifdef GAGENTS_WIFI_C2_LP_CLOCK
uint32_t wifi_low_power_clock_cal(void);
#endif
void wifi_radio_enable(void);
void wifi_radio_disable(void);
void wifi_clock_on(void);
void wifi_clock_off(void);
void station_reset_mac(void);
int wifi_read_mac(uint8_t *mac, unsigned type);
int wifi_phy_country(const char *country);

_Noreturn void wifi_fatal(const char *stage, int error);

#endif
