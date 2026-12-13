#include "ble.h"
#include "irq.h"
#include "kernel.h"
#include "platform.h"
#include "runtime.h"

#include <string.h>

#include "host/ble_hs.h"
#include "nimble/nimble_port.h"
#include "nimble/transport.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

_Static_assert(PROV_WIRE_FRAME_MAX <= BLE_ATT_ATTR_MAX_LEN, "Provisioning frames must fit ATT");

enum { RESPONSE_TIMEOUT_MS = 20000 };
enum mailbox_phase { MAILBOX_IDLE, MAILBOX_PENDING, MAILBOX_PROCESSING, MAILBOX_COMPLETE, MAILBOX_ABANDONED };

static KERNEL_TASK_STACK uint8_t controller_stack[4096];
static KERNEL_TASK_STACK uint8_t host_stack[6144];
static void (*start_radio)(void);
static uint8_t address_type;
static uint16_t connection = BLE_HS_CONN_HANDLE_NONE;
static uint32_t client_generation;
static uint32_t active_client;

static struct {
    enum mailbox_phase phase;
    enum prov_endpoint endpoint;
    uint32_t client;
    uint16_t request_len;
    size_t response_len;
    uint8_t request[PROV_WIRE_FRAME_MAX];
    uint8_t response[PROV_WIRE_FRAME_MAX];
} mailbox;

extern void os_msys_init(void);
extern void os_mempool_module_init(void);
extern void ble_hci_attach(void);

void prov_ble_poll(struct prov_protocol *protocol, uint32_t now_ms)
{
    const uint32_t irq = c3_irq_lock();
    const uint32_t client = active_client;
    const bool pending = mailbox.phase == MAILBOX_PENDING;
    const bool abandoned = mailbox.phase == MAILBOX_ABANDONED;
    const uint32_t request_client = mailbox.client;
    const enum prov_endpoint endpoint = mailbox.endpoint;
    const uint16_t request_len = mailbox.request_len;
    if (abandoned) {
        prov_zero(mailbox.request, sizeof(mailbox.request));
        mailbox.phase = MAILBOX_IDLE;
    } else if (pending) {
        mailbox.phase = MAILBOX_PROCESSING;
    }
    c3_irq_unlock(irq);

    if (protocol->client && protocol->client != client) {
        prov_protocol_close(protocol, protocol->client);
    }
    if (abandoned) {
        prov_protocol_close(protocol, request_client);
    }
    if (!pending) {
        return;
    }

    const size_t len = prov_protocol_exchange(protocol, request_client, now_ms, endpoint,
                                              mailbox.request, request_len, mailbox.response);
    prov_zero(mailbox.request, sizeof(mailbox.request));

    const uint32_t reply_irq = c3_irq_lock();
    const bool timed_out = mailbox.phase == MAILBOX_ABANDONED;
    if (timed_out) {
        prov_zero(mailbox.response, sizeof(mailbox.response));
        mailbox.phase = MAILBOX_IDLE;
    } else {
        mailbox.response_len = len;
        mailbox.phase = MAILBOX_COMPLETE;
    }
    c3_irq_unlock(reply_irq);
    if (timed_out) {
        prov_protocol_close(protocol, request_client);
    } else {
        kernel_wake(&mailbox);
    }
}

static int write_endpoint(struct os_mbuf *om, enum prov_endpoint endpoint)
{
    const uint16_t len = OS_MBUF_PKTLEN(om);
    if (!len || len > sizeof(mailbox.request)) {
        return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
    }
    const uint64_t deadline = kernel_now_ticks() + (uint64_t)RESPONSE_TIMEOUT_MS * PLATFORM_TICKS_PER_MS;
    uint32_t irq = c3_irq_lock();
    if (mailbox.phase != MAILBOX_IDLE) {
        c3_irq_unlock(irq);
        return BLE_ATT_ERR_INSUFFICIENT_RES;
    }

    prov_zero(mailbox.response, sizeof(mailbox.response));
    mailbox.response_len = 0;
    if (os_mbuf_copydata(om, 0, len, mailbox.request)) {
        prov_zero(mailbox.request, sizeof(mailbox.request));
        c3_irq_unlock(irq);
        return BLE_ATT_ERR_UNLIKELY;
    }
    mailbox.client = active_client;
    mailbox.endpoint = endpoint;
    mailbox.request_len = len;
    mailbox.phase = MAILBOX_PENDING;
    while (mailbox.phase != MAILBOX_COMPLETE) {
        if (kernel_deadline_reached(kernel_now_ticks(), deadline)) {
            mailbox.phase = MAILBOX_ABANDONED;
            c3_irq_unlock(irq);
            return BLE_ATT_ERR_UNLIKELY;
        }
        kernel_wait_locked(&mailbox, deadline, true, irq);
        irq = c3_irq_lock();
    }
    mailbox.phase = MAILBOX_IDLE;
    const int result = mailbox.response_len ? 0 : BLE_ATT_ERR_UNLIKELY;
    c3_irq_unlock(irq);
    return result;
}

struct endpoint {
    enum prov_endpoint id;
    const char *name;
};

static int endpoint_io(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctx, void *arg)
{
    (void)attr;
    const struct endpoint *endpoint = arg;
    if (conn == BLE_HS_CONN_HANDLE_NONE || conn != connection) {
        return BLE_ATT_ERR_UNLIKELY;
    }
    switch (ctx->op) {
    case BLE_GATT_ACCESS_OP_WRITE_CHR:
        // NimBLE calls once with the reassembled value after Execute Write.
        return write_endpoint(ctx->om, endpoint->id);
    case BLE_GATT_ACCESS_OP_READ_CHR:
        if (mailbox.endpoint != endpoint->id || mailbox.client != active_client ||
            !mailbox.response_len) {
            return BLE_ATT_ERR_UNLIKELY;
        }
        // NimBLE applies the ATT Read Blob offset and negotiated MTU itself.
        return os_mbuf_append(ctx->om, mailbox.response, (uint16_t)mailbox.response_len)
                   ? BLE_ATT_ERR_INSUFFICIENT_RES : 0;
    default:
        return BLE_ATT_ERR_REQ_NOT_SUPPORTED;
    }
}

static int endpoint_name(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctx, void *arg)
{
    (void)conn;
    (void)attr;
    const struct endpoint *endpoint = arg;
    if (ctx->op != BLE_GATT_ACCESS_OP_READ_DSC) {
        return BLE_ATT_ERR_REQ_NOT_SUPPORTED;
    }
    return os_mbuf_append(ctx->om, endpoint->name, (uint16_t)strlen(endpoint->name))
               ? BLE_ATT_ERR_INSUFFICIENT_RES : 0;
}

#define SERVICE_UUID(lo, hi) BLE_UUID128_INIT( \
    0xc2, 0x88, 0x9d, 0x2c, 0x41, 0x5f, 0x28, 0xb6, 0x45, 0x40, 0xb8, 0x65, lo, hi, 0x8a, 0xfe)

static const ble_uuid128_t service_uuid = SERVICE_UUID(0x0c, 0x51);
static const ble_uuid16_t description_uuid = BLE_UUID16_INIT(0x2901);

#define DECLARE_ENDPOINT(symbol, low, index, label) \
    static struct endpoint symbol = {.id = index, .name = label}; \
    static const ble_uuid128_t symbol##_uuid = SERVICE_UUID(low, 0xff); \
    static struct ble_gatt_dsc_def symbol##_description[] = { \
        {.uuid = &description_uuid.u, .att_flags = BLE_ATT_F_READ, .access_cb = endpoint_name, .arg = &symbol}, \
        {0}, \
    }

DECLARE_ENDPOINT(control, 0x4f, PROV_ENDPOINT_CONTROL, "prov-ctrl");
DECLARE_ENDPOINT(session, 0x51, PROV_ENDPOINT_SESSION, "prov-session");
DECLARE_ENDPOINT(config, 0x52, PROV_ENDPOINT_CONFIG, "prov-config");
DECLARE_ENDPOINT(version, 0x53, PROV_ENDPOINT_VERSION, "proto-ver");

#define CHARACTERISTIC(name) \
    {.uuid = &name##_uuid.u, .access_cb = endpoint_io, .arg = &name, .descriptors = name##_description, \
     .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_WRITE}

static const struct ble_gatt_chr_def characteristics[] = {
    CHARACTERISTIC(control),
    CHARACTERISTIC(session),
    CHARACTERISTIC(config),
    CHARACTERISTIC(version),
    {0},
};

static const struct ble_gatt_svc_def services[] = {
    {.type = BLE_GATT_SVC_TYPE_PRIMARY, .uuid = &service_uuid.u, .characteristics = characteristics},
    {0},
};

static void check(int rc, const char *operation)
{
    if (rc) {
        ets_printf("PROV BLE %s error=%d\r\n", operation, rc);
        ble_fail(operation);
    }
}

static void retire_connection(void)
{
    const uint32_t irq = c3_irq_lock();
    active_client = 0;
    connection = BLE_HS_CONN_HANDLE_NONE;
    mailbox.response_len = 0;
    if (mailbox.phase == MAILBOX_IDLE) {
        prov_zero(mailbox.response, sizeof(mailbox.response));
    }
    c3_irq_unlock(irq);
}

static void advertise(void);

static int gap_event(struct ble_gap_event *event, void *arg)
{
    (void)arg;
    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (event->connect.status == 0) {
            const uint32_t irq = c3_irq_lock();
            if (++client_generation == 0) {
                ++client_generation;
            }
            active_client = client_generation;
            connection = event->connect.conn_handle;
            c3_irq_unlock(irq);
            ets_printf("PROV BLE_CONNECTED\r\n");
        } else {
            advertise();
        }
        break;
    case BLE_GAP_EVENT_DISCONNECT:
        retire_connection();
        ets_printf("PROV BLE_DISCONNECTED reason=%d\r\n", event->disconnect.reason);
        advertise();
        break;
    case BLE_GAP_EVENT_ADV_COMPLETE:
        if (connection == BLE_HS_CONN_HANDLE_NONE && !ble_gap_adv_active()) {
            advertise();
        }
        break;
    default:
        break;
    }
    return 0;
}

static void advertise(void)
{
    static const char name[] = PROV_BLE_NAME;
    const struct ble_hs_adv_fields fields = {
        .flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP,
        .uuids128 = &service_uuid,
        .num_uuids128 = 1,
        .uuids128_is_complete = 1,
    };
    const struct ble_hs_adv_fields scan_response = {
        .name = (const uint8_t *)name,
        .name_len = sizeof(name) - 1,
        .name_is_complete = 1,
    };
    const struct ble_gap_adv_params params = {
        .conn_mode = BLE_GAP_CONN_MODE_UND,
        .disc_mode = BLE_GAP_DISC_MODE_GEN,
    };
    check(ble_gap_adv_set_fields(&fields), "advertising data");
    check(ble_gap_adv_rsp_set_fields(&scan_response), "advertising scan response");
    check(ble_gap_adv_start(address_type, NULL, BLE_HS_FOREVER, &params, gap_event, NULL),
          "advertising start");
    ets_printf("PROV BLE_READY name=" PROV_BLE_NAME "\r\n");
}

static void on_sync(void)
{
    check(ble_hs_id_infer_auto(0, &address_type), "select address");
    advertise();
}

static void on_reset(int reason)
{
    retire_connection();
    ets_printf("PROV BLE_RESET reason=%d\r\n", reason);
}

static void host_task(void)
{
    start_radio();
    os_mempool_module_init();
    check(ble_buf_alloc(), "NimBLE buffer allocation");
    os_msys_init();
    ble_npl_eventq_init(nimble_port_get_dflt_eventq());
    ble_transport_init();
    ble_transport_hs_init();
    ble_hs_cfg.sync_cb = on_sync;
    ble_hs_cfg.reset_cb = on_reset;
    ble_svc_gap_init();
    ble_svc_gatt_init();
    check(ble_svc_gap_device_name_set(PROV_BLE_NAME), "GAP device name");
    check(ble_gatts_count_cfg(services), "GATT resource count");
    check(ble_gatts_add_svcs(services), "GATT service registration");
    ble_hci_attach();
    for (;;) {
        struct ble_npl_event *event = ble_npl_eventq_get(nimble_port_get_dflt_eventq(),
                                                        BLE_NPL_TIME_FOREVER);
        ble_npl_event_run(event);
    }
}

bool prov_ble_start(void (*radio_start)(void))
{
    if (!radio_start || start_radio) {
        return false;
    }
    start_radio = radio_start;
    return kernel_task_create(host_task, host_stack, sizeof(host_stack)) &&
           kernel_task_create(ble_controller_task, controller_stack, sizeof(controller_stack));
}
