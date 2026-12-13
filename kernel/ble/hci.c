/*
 * VHCI framing follows ESP-IDF v6.0.1
 * (8c19b156084a0753687347cca1f5355782893533)
 * components/bt/host/nimble/esp-hci/src/esp_nimble_hci.c.
 *
 * SPDX-FileCopyrightText: 2015-2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */
#include "kernel.h"
#include "radio.h"
#include "runtime.h"

#include "host/ble_hs.h"
#include "nimble/transport.h"
#include "os/os_mbuf.h"

#include <string.h>

static int receive(uint8_t *packet, uint16_t length)
{
    if (length < 1) {
        return -1;
    }
    const uint8_t *payload = packet + 1;
    const uint16_t count = length - 1;
    if (packet[0] == BLE_HCI_EVT) {
        if (count < 2 || count != 2 + payload[1] || count > MYNEWT_VAL(BLE_TRANSPORT_EVT_SIZE)) {
            return -1;
        }
        void *event = ble_transport_alloc_evt(0);
        if (!event) {
            return -1;
        }
        memcpy(event, payload, count);
        return ble_transport_to_hs_evt_impl(event);
    }
    if (packet[0] == BLE_HCI_ACL) {
        if (count < 4 || count != 4 + (payload[2] | ((uint16_t)payload[3] << 8)) ||
            count > MYNEWT_VAL(BLE_TRANSPORT_ACL_SIZE) + 4) {
            return -1;
        }
        struct os_mbuf *data = ble_transport_alloc_acl_from_ll();
        if (!data) {
            return -1;
        }
        if (os_mbuf_append(data, payload, count) != 0) {
            os_mbuf_free_chain(data);
            return -1;
        }
        return ble_transport_to_hs_acl_impl(data);
    }
    return -1;
}

static void send_available(void)
{
    /* A pending TX yields to the controller between slot checks. */
}

void ble_hci_attach(void)
{
    static const struct vhci_callback callback = {send_available, receive};
    if (API_vhci_host_register_callback(&callback) != 0) {
        ble_fail("VHCI callback registration");
    }
}

static int send(uint8_t *packet, uint16_t count)
{
    const uint64_t start = kernel_now_ticks();
    while (!API_vhci_host_check_send_available()) {
        if (!ble_wait(start, 1000)) {
            return BLE_HS_ETIMEOUT;
        }
    }
    API_vhci_host_send_packet(packet, count);
    return 0;
}

int ble_transport_to_ll_cmd_impl(void *buffer)
{
    const uint8_t *command = buffer;
    uint8_t packet[1 + 3 + UINT8_MAX] = {BLE_HCI_CMD};
    uint16_t count = 3 + command[2];
    memcpy(packet + 1, command, count);
    int rc = send(packet, count + 1);
    ble_transport_free(buffer);
    return rc;
}

int ble_transport_to_ll_acl_impl(struct os_mbuf *buffer)
{
    uint8_t packet[1 + 4 + MYNEWT_VAL(BLE_TRANSPORT_ACL_SIZE)] = {BLE_HCI_ACL};
    int count = OS_MBUF_PKTLEN(buffer);
    int rc = BLE_HS_EMSGSIZE;
    if (count >= 4 && count <= (int)sizeof(packet) - 1 &&
        os_mbuf_copydata(buffer, 0, count, packet + 1) == 0) {
        rc = send(packet, count + 1);
    }
    os_mbuf_free_chain(buffer);
    return rc;
}
