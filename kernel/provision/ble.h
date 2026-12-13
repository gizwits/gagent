#ifndef GAGENTS_PROVISION_BLE_H
#define GAGENTS_PROVISION_BLE_H

#include "protocol.h"

#define PROV_BLE_NAME "PROV_GAGENTS"

// Called at app task registration, only when BLE is the selected entry.
bool prov_ble_start(void (*radio_start)(void));

// Called by the provisioning/network task, which owns the protocol instance.
void prov_ble_poll(struct prov_protocol *protocol, uint32_t now_ms);

#endif
