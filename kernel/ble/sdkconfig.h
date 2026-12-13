#ifndef GAGENTS_BLE_PHY_CONFIG_H
#define GAGENTS_BLE_PHY_CONFIG_H

/* Inputs to the pinned SoC's phy_init_data.c and the shared Host. */
#ifdef GAGENTS_BLE_C2
#define CONFIG_IDF_TARGET_ESP32C2 1
#define GAGENTS_BLE_DEVICE_NAME "GAgents-C2"
#else
#define CONFIG_IDF_TARGET_ESP32C3 1
#define GAGENTS_BLE_DEVICE_NAME "GAgents-C3"
#endif
#define CONFIG_ESP_PHY_MAX_TX_POWER 20

#endif
