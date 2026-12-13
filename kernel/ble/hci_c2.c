/*
 * Controller-side buffer ownership and VHCI framing follow ESP-IDF v6.0.1
 * (8c19b156084a0753687347cca1f5355782893533),
 * components/bt/porting/transport/driver/vhci/hci_driver_standard.c.
 *
 * SPDX-FileCopyrightText: 2022-2025 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */
#include "radio.h"
#include "runtime.h"

#include "nimble/transport.h"
#include "os/os_mbuf.h"

#include <string.h>

enum {
    CONTROLLER_POOL_BLOCKS = 24,
    SMALL_BLOCK = 128,
    LARGE_BLOCK = 320,
    CMD_BUFFER_TYPE = 3,
    ACL_LEADING_BYTES = 4,
    ACL_HEADER_BYTES = 4,
    EVENT_HEADER_BYTES = 2,
};

static struct os_mempool small_pool;
static struct os_mempool large_pool;
static struct os_mbuf_pool small_mbuf_pool;
static struct os_mbuf_pool large_mbuf_pool;
static os_membuf_t small_storage[OS_MEMPOOL_SIZE(CONTROLLER_POOL_BLOCKS, SMALL_BLOCK)];
static os_membuf_t large_storage[OS_MEMPOOL_SIZE(CONTROLLER_POOL_BLOCKS, LARGE_BLOCK)];
static const struct vhci_callback *host_callback;

extern void os_mempool_module_init(void);
extern void r_os_mempool_module_init(void);
extern int r_os_mempool_init(struct os_mempool *, uint16_t, uint32_t, void *, const char *);
extern int r_os_mbuf_pool_init(struct os_mbuf_pool *, struct os_mempool *, uint16_t, uint16_t);
extern void r_os_msys_reset(void);
extern int r_os_msys_register(struct os_mbuf_pool *);
extern struct os_mbuf *r_os_msys_get_pkthdr(uint16_t, uint16_t);
extern int r_os_mbuf_copydata(const struct os_mbuf *, int, int, void *);
extern int r_os_mbuf_append(struct os_mbuf *, const void *, uint16_t);
extern int r_os_mbuf_free_chain(struct os_mbuf *);
extern void r_ble_hci_trans_cfg_hs(int (*)(uint8_t *, void *), void *,
                                  int (*)(struct os_mbuf *, void *), void *);
extern uint8_t *r_ble_hci_trans_buf_alloc(int);
extern void r_ble_hci_trans_buf_free(uint8_t *);
extern int r_ble_hci_trans_hs_cmd_tx(uint8_t *);
extern int r_ble_hci_trans_hs_acl_tx(struct os_mbuf *);

_Static_assert(sizeof(struct os_mbuf) == 16, "C2 controller mbuf ABI");
_Static_assert(sizeof(struct os_mbuf_pkthdr) == 8, "C2 controller packet header ABI");

static void add_controller_pool(struct os_mempool *storage_pool, struct os_mbuf_pool *pool,
                                os_membuf_t *storage, uint16_t block_size, const char *name)
{
    if (r_os_mempool_init(storage_pool, CONTROLLER_POOL_BLOCKS, block_size, storage, name) ||
        r_os_mbuf_pool_init(pool, storage_pool, block_size, CONTROLLER_POOL_BLOCKS) ||
        r_os_msys_register(pool)) {
        ble_fail("C2 controller MSYS pool");
    }
}

void c2_controller_pools_init(void)
{
    /* The ROM controller and source-built Host maintain separate MSYS lists. */
    os_mempool_module_init();
    r_os_mempool_module_init();
    r_os_msys_reset();
    add_controller_pool(&small_pool, &small_mbuf_pool, small_storage, SMALL_BLOCK, "c2_ble_128");
    add_controller_pool(&large_pool, &large_mbuf_pool, large_storage, LARGE_BLOCK, "c2_ble_320");
}

static int receive_event(uint8_t *event, void *arg)
{
    (void)arg;
    if (!host_callback) {
        r_ble_hci_trans_buf_free(event);
        return 0;
    }
    uint8_t packet[1 + EVENT_HEADER_BYTES + UINT8_MAX] = {BLE_HCI_EVT};
    const uint16_t length = EVENT_HEADER_BYTES + event[1];
    memcpy(packet + 1, event, length);
    r_ble_hci_trans_buf_free(event);
    return host_callback->receive(packet, length + 1);
}

static int receive_acl(struct os_mbuf *buffer, void *arg)
{
    (void)arg;
    if (!host_callback) {
        r_os_mbuf_free_chain(buffer);
        return 0;
    }
    uint8_t packet[1 + ACL_HEADER_BYTES + UINT8_MAX] = {BLE_HCI_ACL};
    const uint16_t length = OS_MBUF_PKTLEN(buffer);
    const bool copied = length <= sizeof(packet) - 1 &&
                        r_os_mbuf_copydata(buffer, 0, length, packet + 1) == 0;
    r_os_mbuf_free_chain(buffer);
    return copied ? host_callback->receive(packet, length + 1) : -1;
}

void c2_hci_prepare(void)
{
    r_ble_hci_trans_cfg_hs(receive_event, NULL, receive_acl, NULL);
}

int API_vhci_host_register_callback(const struct vhci_callback *callback)
{
    host_callback = callback;
    return 0;
}

bool API_vhci_host_check_send_available(void)
{
    return host_callback != NULL;
}

void API_vhci_host_send_packet(uint8_t *packet, uint16_t length)
{
    if (packet[0] == BLE_HCI_CMD) {
        uint8_t *command = r_ble_hci_trans_buf_alloc(CMD_BUFFER_TYPE);
        if (!command) {
            ble_fail("C2 controller command buffer");
        }
        memcpy(command, packet + 1, length - 1);
        if (r_ble_hci_trans_hs_cmd_tx(command)) {
            ble_fail("C2 controller command send");
        }
    } else if (packet[0] == BLE_HCI_ACL) {
        struct os_mbuf *buffer = r_os_msys_get_pkthdr(length - 1, ACL_LEADING_BYTES);
        if (!buffer) {
            ble_fail("C2 controller ACL buffer");
        }
        if (r_os_mbuf_append(buffer, packet + 1, length - 1)) {
            r_os_mbuf_free_chain(buffer);
            ble_fail("C2 controller ACL length");
        }
        if (r_ble_hci_trans_hs_acl_tx(buffer)) {
            ble_fail("C2 controller ACL send");
        }
    }
}
