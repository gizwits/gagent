#ifndef GAGENTS_WIFI_SOFTAP_DRIVER_H
#define GAGENTS_WIFI_SOFTAP_DRIVER_H

#include <stdbool.h>
#include <stdint.h>

#ifdef GAGENTS_WIFI_C2
#define SOFTAP_SSID "GAgents-C2-AP"
#else
#define SOFTAP_SSID "GAgents-C3-AP"
#endif
#define SOFTAP_CHANNEL 6

bool softap_driver_start(const uint8_t password[64]);
void softap_driver_stop(void);

#ifdef GAGENTS_WIFI_C2
bool softap_driver_check_bssid(const uint8_t netif_mac[6]);
#endif

#endif
