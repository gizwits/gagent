#ifndef GAGENTS_BLE_RADIO_H
#define GAGENTS_BLE_RADIO_H

#include <stdbool.h>
#include <stdint.h>

struct vhci_callback {
    void (*send_available)(void);
    int (*receive)(uint8_t *, uint16_t);
};

void c3_radio_start(void);
void c3_read_base_mac(uint8_t mac[6]);
#ifdef GAGENTS_WIFI_STATION
void c3_radio_clock_init(void);
#endif
void c2_controller_pools_init(void);
void c2_hci_prepare(void);

bool API_vhci_host_check_send_available(void);
void API_vhci_host_send_packet(uint8_t *, uint16_t);
int API_vhci_host_register_callback(const struct vhci_callback *);

#endif
