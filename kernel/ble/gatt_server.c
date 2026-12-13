/*
 * Service and characteristic from the NimBLE_GATT_Server example,
 * ESP-IDF v6.0.1 (8c19b156084a0753687347cca1f5355782893533).
 *
 * SPDX-FileCopyrightText: 2024-2025 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Unlicense OR CC0-1.0
 */
#include "irq.h"
#include "kernel.h"
#include "radio.h"
#include "runtime.h"
#include "sdkconfig.h"

#include "host/ble_hs.h"
#include "nimble/nimble_port.h"
#include "nimble/transport.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

static const char device_name[] = GAGENTS_BLE_DEVICE_NAME;
static const ble_uuid16_t service_uuid = BLE_UUID16_INIT(0x180d);
static const ble_uuid16_t characteristic_uuid = BLE_UUID16_INIT(0x2a37);
static const uint8_t measurement[] = {0x00, 0x48};

static KERNEL_TASK_STACK unsigned char controller_stack[4096];
static KERNEL_TASK_STACK unsigned char host_stack[6144];
static uint8_t address_type;

extern void os_msys_init(void);
extern void os_mempool_module_init(void);
extern void ble_hci_attach(void);

static void check(int rc, const char *operation)
{
    if (rc) {
        ets_printf("NimBLE operation %s returned %d\r\n", operation, rc);
        ble_fail(operation);
    }
}

#ifdef GAGENTS_BLE_DIAG
static struct ble_npl_callout ram_snapshot;
static bool ram_snapshot_scheduled;

static void report_free_ram(struct ble_npl_event *event)
{
    (void)event;
    ble_report_free_ram();
}

static void schedule_ram_snapshot(void)
{
    if (ram_snapshot_scheduled) {
        return;
    }
    check(ble_npl_callout_init(&ram_snapshot, nimble_port_get_dflt_eventq(), report_free_ram, NULL),
          "initialize RAM snapshot");
    check(ble_npl_callout_reset(&ram_snapshot, ble_npl_time_ms_to_ticks32(1000)),
          "schedule RAM snapshot");
    ram_snapshot_scheduled = true;
}
#endif

static int read_measurement(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctx, void *arg)
{
    (void)attr;
    (void)arg;
    if (ctx->op != BLE_GATT_ACCESS_OP_READ_CHR) {
        return BLE_ATT_ERR_REQ_NOT_SUPPORTED;
    }
    if (os_mbuf_append(ctx->om, measurement, sizeof(measurement))) {
        return BLE_ATT_ERR_INSUFFICIENT_RES;
    }
    if (conn != BLE_HS_CONN_HANDLE_NONE) {
        ets_printf("BLE ATT read: conn=%u uuid=2A37 value=0048\r\n", (unsigned)conn);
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

static void advertise(void);

static int gap_event(struct ble_gap_event *event, void *arg)
{
    (void)arg;
    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (event->connect.status == 0) {
            ets_printf("BLE connected: conn=%u\r\n", (unsigned)event->connect.conn_handle);
        } else {
            advertise();
        }
        break;
    case BLE_GAP_EVENT_DISCONNECT:
        ets_printf("BLE disconnected: reason=%d\r\n", event->disconnect.reason);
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
        .name = (const uint8_t *)device_name,
        .name_len = sizeof(device_name) - 1,
        .name_is_complete = 1,
    };
    const struct ble_gap_adv_params params = {
        .conn_mode = BLE_GAP_CONN_MODE_UND,
        .disc_mode = BLE_GAP_DISC_MODE_GEN,
    };

    check(ble_gap_adv_set_fields(&fields), "advertising data");
    check(ble_gap_adv_start(address_type, NULL, BLE_HS_FOREVER, &params, gap_event, NULL),
          "advertising start");
#ifdef GAGENTS_BLE_DIAG
    schedule_ram_snapshot();
#endif
    ets_printf("BLE advertising: name=" GAGENTS_BLE_DEVICE_NAME
               " service=180D characteristic=2A37 value=0048\r\n");
}

static void on_sync(void)
{
    check(ble_hs_id_infer_auto(0, &address_type), "select address");
    advertise();
}

static void on_reset(int reason)
{
    ets_printf("NimBLE reset: reason=%d\r\n", reason);
}

static void host_task(void)
{
    c3_radio_start();
#ifndef GAGENTS_BLE_C2
    os_mempool_module_init();
#endif
    check(ble_buf_alloc(), "NimBLE buffer allocation");
    os_msys_init();
    ble_npl_eventq_init(nimble_port_get_dflt_eventq());
    ble_transport_init();
    ble_transport_hs_init();
    ble_hs_cfg.sync_cb = on_sync;
    ble_hs_cfg.reset_cb = on_reset;
    ble_svc_gap_init();
    ble_svc_gatt_init();
    check(ble_svc_gap_device_name_set(device_name), "GAP device name");
    check(ble_gatts_count_cfg(services), "GATT resource count");
    check(ble_gatts_add_svcs(services), "GATT service registration");
    ble_hci_attach();
    ets_printf("NimBLE Host: event loop\r\n");
    for (;;) {
        struct ble_npl_event *event = ble_npl_eventq_get(nimble_port_get_dflt_eventq(),
                                                        BLE_NPL_TIME_FOREVER);
        ble_npl_event_run(event);
    }
}

void app_init(void)
{
    c3_irq_init();
    if (!kernel_task_create(host_task, host_stack, sizeof(host_stack)) ||
        !kernel_task_create(ble_controller_task, controller_stack, sizeof(controller_stack))) {
        ble_fail("BLE task creation");
    }
}
