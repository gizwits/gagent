/*
 * Minimal workload based on the ESP-IDF v6.0.1 NimBLE_GATT_Server example.
 *
 * SPDX-FileCopyrightText: 2024-2025 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Unlicense OR CC0-1.0
 */
#include <stdlib.h>

#include "esp_rom_sys.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "host/ble_hs.h"
#include "nimble/nimble_port.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

#if CONFIG_GAGENTS_BLE_DIAGNOSTICS
#include "esp_heap_caps.h"
#endif

#define DEVICE_NAME CONFIG_BT_NIMBLE_SVC_GAP_DEVICE_NAME

static const ble_uuid16_t service_uuid = BLE_UUID16_INIT(0x180d);
static const ble_uuid16_t characteristic_uuid = BLE_UUID16_INIT(0x2a37);
static const uint8_t measurement[] = {0x00, 0x48};
static uint8_t address_type;

static void check(int rc, const char *operation)
{
    if (rc != 0) {
        esp_rom_printf("NimBLE operation %s returned %d\r\n", operation, rc);
        abort();
    }
}

static int read_measurement(uint16_t connection, uint16_t attribute,
                            struct ble_gatt_access_ctxt *context, void *argument)
{
    (void)attribute;
    (void)argument;
    if (context->op != BLE_GATT_ACCESS_OP_READ_CHR) {
        return BLE_ATT_ERR_REQ_NOT_SUPPORTED;
    }
    if (os_mbuf_append(context->om, measurement, sizeof(measurement)) != 0) {
        return BLE_ATT_ERR_INSUFFICIENT_RES;
    }
    if (connection != BLE_HS_CONN_HANDLE_NONE) {
        esp_rom_printf("BLE ATT read: conn=%u uuid=2A37 value=0048\r\n", (unsigned)connection);
    }
    return 0;
}

static const struct ble_gatt_chr_def characteristics[] = {
    {
        .uuid = &characteristic_uuid.u,
        .access_cb = read_measurement,
        .flags = BLE_GATT_CHR_F_READ,
    },
    {0},
};

static const struct ble_gatt_svc_def services[] = {
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = &service_uuid.u,
        .characteristics = characteristics,
    },
    {0},
};

#if CONFIG_GAGENTS_BLE_DIAGNOSTICS
enum { RAM_CAPS = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT };
static struct ble_npl_callout ram_probe;
static long probe_heap_bytes;

static void report_ram(struct ble_npl_event *event)
{
    (void)event;
    const size_t free_bytes = heap_caps_get_free_size(RAM_CAPS);
    const size_t largest_block = heap_caps_get_largest_free_block(RAM_CAPS);
    esp_rom_printf("BLE_RAM free_bytes=%lu largest_block=%lu\r\n",
                   (unsigned long)free_bytes, (unsigned long)largest_block);
    esp_rom_printf("BLE_RAM_PROBE heap_bytes=%ld\r\n", probe_heap_bytes);
}

static void schedule_ram_probe(void)
{
    if (ram_probe.co != NULL) {
        return;
    }
    const long free_before = (long)heap_caps_get_free_size(RAM_CAPS);
    check(ble_npl_callout_init(&ram_probe, nimble_port_get_dflt_eventq(), report_ram, NULL),
          "RAM probe init");
    check(ble_npl_callout_reset(&ram_probe, ble_npl_time_ms_to_ticks32(1000)), "RAM probe start");
    probe_heap_bytes = free_before - (long)heap_caps_get_free_size(RAM_CAPS);
}
#endif

static void advertise(void);

static int gap_event(struct ble_gap_event *event, void *argument)
{
    (void)argument;
    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (event->connect.status == 0) {
            esp_rom_printf("BLE connected: conn=%u\r\n", (unsigned)event->connect.conn_handle);
        } else {
            advertise();
        }
        break;
    case BLE_GAP_EVENT_DISCONNECT:
        esp_rom_printf("BLE disconnected: reason=%d\r\n", event->disconnect.reason);
        advertise();
        break;
    case BLE_GAP_EVENT_ADV_COMPLETE:
        advertise();
        break;
    default:
        break;
    }
    return 0;
}

static void advertise(void)
{
    const struct ble_hs_adv_fields fields = {
        .flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP,
        .uuids16 = &service_uuid,
        .num_uuids16 = 1,
        .uuids16_is_complete = 1,
        .name = (const uint8_t *)DEVICE_NAME,
        .name_len = sizeof(DEVICE_NAME) - 1,
        .name_is_complete = 1,
    };
    const struct ble_gap_adv_params parameters = {
        .conn_mode = BLE_GAP_CONN_MODE_UND,
        .disc_mode = BLE_GAP_DISC_MODE_GEN,
    };
    check(ble_gap_adv_set_fields(&fields), "advertising data");
    check(ble_gap_adv_start(address_type, NULL, BLE_HS_FOREVER, &parameters, gap_event, NULL),
          "advertising start");
    esp_rom_printf("BLE advertising: name=" DEVICE_NAME " service=180D characteristic=2A37 value=0048\r\n");
#if CONFIG_GAGENTS_BLE_DIAGNOSTICS
    schedule_ram_probe();
#endif
}

static void on_sync(void)
{
    check(ble_hs_id_infer_auto(0, &address_type), "select address");
    advertise();
}

static void on_reset(int reason)
{
    esp_rom_printf("NimBLE reset: reason=%d\r\n", reason);
}

static void host_task(void *argument)
{
    (void)argument;
    esp_rom_printf("NimBLE Host: event loop\r\n");
    nimble_port_run();
    vTaskDelete(NULL);
}

void app_main(void)
{
    check(nimble_port_init(), "initialize NimBLE");
    ble_hs_cfg.sync_cb = on_sync;
    ble_hs_cfg.reset_cb = on_reset;
    ble_svc_gap_init();
    ble_svc_gatt_init();
    check(ble_svc_gap_device_name_set(DEVICE_NAME), "GAP device name");
    check(ble_gatts_count_cfg(services), "GATT resource count");
    check(ble_gatts_add_svcs(services), "GATT service registration");
    if (xTaskCreate(host_task, "NimBLE Host", CONFIG_BT_NIMBLE_HOST_TASK_STACK_SIZE,
                    NULL, 5, NULL) != pdPASS) {
        check(-1, "create NimBLE Host task");
    }
}
