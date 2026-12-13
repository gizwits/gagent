#include "wifi_os.h"
#include "irq.h"
#include "kernel.h"
#include "runtime.h"
#include "softap_driver.h"

#include "esp_private/wifi.h"
#include "esp_wifi.h"
#include "dhcpserver/dhcpserver.h"
#include "lwip/etharp.h"
#include "lwip/init.h"
#include "lwip/timeouts.h"
#include "lwip/udp.h"
#include "netif/ethernet.h"

#include <string.h>

enum { RX_CAPACITY = 8, EVENT_CAPACITY = 12, ETH_MAX = 1514, ETH_HEADER_LEN = 14 };
enum { UDP_PORT = 45550, NONCE_SIZE = 16, AP_START_TIMEOUT_MS = 3000 };
enum { PASSWORD_MIN = 8, PASSWORD_MAX = 63, PASSWORD_TIMEOUT_MS = 60000 };

struct ap_event {
    int32_t id;
    unsigned detail;
};

struct rx_frame {
    void *driver_buffer;
    const void *bytes;
    uint16_t length;
};

esp_event_base_t const WIFI_EVENT = "WIFI_EVENT";
static KERNEL_TASK_STACK uint8_t ap_stack[8192];
static void *event_queue, *rx_queue, *work;
static struct netif netif;
static bool event_overflow;
static bool client_connected;
static ip4_addr_t client_address;
#ifdef GAGENTS_WIFI_DIAG
static bool idle_ram_disqualified;
#endif

extern int uart_rx_one_char(uint8_t *);

_Noreturn void wifi_fatal(const char *stage, int error)
{
    (void)c3_irq_lock();
    ets_printf("WIFI AP_FAIL stage=%s code=%d\r\n", stage, error);
    for (;;) {
        __asm__ volatile ("wfi");
    }
}

uint32_t sys_now(void)
{
    return wifi_time_ms();
}

int32_t softap_event_post(const char *base, int32_t id, void *data, size_t size, uint32_t ticks)
{
    (void)ticks;
    if (base != WIFI_EVENT) {
        return ESP_ERR_INVALID_ARG;
    }

#ifdef GAGENTS_WIFI_DIAG
    if (id == WIFI_EVENT_AP_STACONNECTED || id == WIFI_EVENT_AP_STADISCONNECTED ||
        id == WIFI_EVENT_AP_STOP) {
        // Keep a queued join or stop from racing the idle heap snapshot.
        const uint32_t flags = c3_irq_lock();
        idle_ram_disqualified = true;
        c3_irq_unlock(flags);
    }
#endif

    struct ap_event event = {.id = id};
    switch (id) {
    case WIFI_EVENT_AP_START:
    case WIFI_EVENT_AP_STOP:
        break;
    case WIFI_EVENT_AP_STACONNECTED:
        if (!data || size < sizeof(wifi_event_ap_staconnected_t)) {
            return ESP_ERR_INVALID_ARG;
        }
        event.detail = ((const wifi_event_ap_staconnected_t *)data)->aid;
        break;
    case WIFI_EVENT_AP_STADISCONNECTED:
        if (!data || size < sizeof(wifi_event_ap_stadisconnected_t)) {
            return ESP_ERR_INVALID_ARG;
        }
        event.detail = ((const wifi_event_ap_stadisconnected_t *)data)->reason;
        break;
    default:
        return ESP_OK;
    }

    if (!wifi_queue_send(event_queue, &event, 0)) {
        uint32_t flags = c3_irq_lock();
        event_overflow = true;
        c3_irq_unlock(flags);
        wifi_sem_give(work);
        return ESP_ERR_NO_MEM;
    }
    wifi_sem_give(work);
    return ESP_OK;
}

static bool events_ok(void)
{
    uint32_t flags = c3_irq_lock();
    bool overflow = event_overflow;
    c3_irq_unlock(flags);
    if (overflow) {
        ets_printf("WIFI AP_FAIL stage=event_queue\r\n");
    }
    return !overflow;
}

static bool wait_for_start(void)
{
    const uint32_t start = wifi_time_ms();
    for (;;) {
        uint32_t elapsed = wifi_time_ms() - start;
        struct ap_event event;
        if (elapsed >= AP_START_TIMEOUT_MS ||
            !wifi_queue_recv(event_queue, &event, AP_START_TIMEOUT_MS - elapsed)) {
            ets_printf("WIFI AP_FAIL stage=start_timeout\r\n");
            return false;
        }
        if (!events_ok()) {
            return false;
        }
        if (event.id == WIFI_EVENT_AP_START) {
            return true;
        }
        if (event.id == WIFI_EVENT_AP_STOP) {
            ets_printf("WIFI AP_FAIL stage=stopped\r\n");
            return false;
        }
    }
}

static bool handle_events(void)
{
    struct ap_event event;
    while (wifi_queue_recv(event_queue, &event, 0)) {
        switch (event.id) {
        case WIFI_EVENT_AP_STACONNECTED:
            client_connected = true;
            ip4_addr_set_zero(&client_address);
            ets_printf("WIFI AP_CLIENT_CONNECTED aid=%u\r\n", event.detail);
            break;
        case WIFI_EVENT_AP_STADISCONNECTED:
            client_connected = false;
            ip4_addr_set_zero(&client_address);
            ets_printf("WIFI AP_CLIENT_DISCONNECTED reason=%u\r\n", event.detail);
            break;
        case WIFI_EVENT_AP_STOP:
            return false;
        default:
            break;
        }
    }
    return events_ok();
}

static esp_err_t receive_wifi(void *bytes, uint16_t length, void *driver_buffer)
{
    struct rx_frame frame = {driver_buffer, bytes, length};
    if (length < ETH_HEADER_LEN || length > ETH_MAX || !wifi_queue_send(rx_queue, &frame, 0)) {
        esp_wifi_internal_free_rx_buffer(driver_buffer);
    } else {
        wifi_sem_give(work);
    }
    return ESP_OK;
}

static err_t send_wifi(struct netif *interface, struct pbuf *packet)
{
    (void)interface;
    uint8_t bytes[ETH_MAX];
    if (packet->tot_len > sizeof(bytes) ||
        pbuf_copy_partial(packet, bytes, packet->tot_len, 0) != packet->tot_len) {
        return ERR_BUF;
    }
    return esp_wifi_internal_tx(WIFI_IF_AP, bytes, packet->tot_len) == ESP_OK ? ERR_OK : ERR_IF;
}

static err_t interface_init(struct netif *interface)
{
    interface->name[0] = 'a';
    interface->name[1] = 'p';
    interface->hwaddr_len = 6;
    if (esp_wifi_get_mac(WIFI_IF_AP, interface->hwaddr) != ESP_OK) {
        return ERR_IF;
    }
#ifdef GAGENTS_WIFI_C2
    if (!softap_driver_check_bssid(interface->hwaddr)) {
        return ERR_IF;
    }
#endif
    interface->mtu = 1500;
    interface->flags = NETIF_FLAG_BROADCAST | NETIF_FLAG_ETHARP | NETIF_FLAG_ETHERNET;
    interface->output = etharp_output;
    interface->linkoutput = send_wifi;
    return ERR_OK;
}

static void network_step(void)
{
    struct rx_frame frame;
    // Service the lwIP timers even if the receive queue stays busy.
    for (unsigned i = 0; i < RX_CAPACITY && wifi_queue_recv(rx_queue, &frame, 0); ++i) {
        struct pbuf *packet = client_connected ? pbuf_alloc(PBUF_RAW, frame.length, PBUF_POOL) : NULL;
        err_t copied = packet ? pbuf_take(packet, frame.bytes, frame.length) : ERR_MEM;
        esp_wifi_internal_free_rx_buffer(frame.driver_buffer);
        if (packet && (copied != ERR_OK || netif.input(packet, &netif) != ERR_OK)) {
            pbuf_free(packet);
        }
    }
    sys_check_timeouts();
}

static void new_lease(void *arg, uint8_t ip[4], uint8_t mac[6])
{
    (void)arg;
    (void)mac;
    IP4_ADDR(&client_address, ip[0], ip[1], ip[2], ip[3]);
    ets_printf("WIFI AP_LEASE addr=%u.%u.%u.%u\r\n", ip[0], ip[1], ip[2], ip[3]);
}

static void udp_receive(void *arg, struct udp_pcb *pcb, struct pbuf *packet,
                        const ip_addr_t *peer, uint16_t port)
{
    (void)arg;
    if (packet->tot_len == NONCE_SIZE && port != 0 && !ip4_addr_isany(&client_address) &&
        ip4_addr_eq(peer, &client_address) && ip4_addr_eq(ip_current_dest_addr(), netif_ip4_addr(&netif))) {
        struct pbuf *reply = pbuf_alloc(PBUF_TRANSPORT, NONCE_SIZE, PBUF_RAM);
        if (reply) {
            uint8_t *nonce = reply->payload;
            if (pbuf_copy_partial(packet, nonce, NONCE_SIZE, 0) == NONCE_SIZE &&
                udp_sendto(pcb, reply, peer, port) == ERR_OK) {
                static const char digits[] = "0123456789abcdef";
                char hex[2 * NONCE_SIZE + 1], address[16];
                for (unsigned i = 0; i < NONCE_SIZE; ++i) {
                    hex[2 * i] = digits[nonce[i] >> 4];
                    hex[2 * i + 1] = digits[nonce[i] & 0x0f];
                }
                hex[2 * NONCE_SIZE] = '\0';
                ets_printf("WIFI AP_UDP_OK peer=%s:%u bytes=%u nonce=%s\r\n",
                           ip4addr_ntoa_r(peer, address, sizeof(address)), port, NONCE_SIZE, hex);
            }
            pbuf_free(reply);
        }
    }
    pbuf_free(packet);
}

static bool read_password(uint8_t password[PASSWORD_MAX + 1])
{
    ets_printf("WIFI AP_INPUT password\r\n");
    const uint32_t start = wifi_time_ms();
    size_t length = 0;
    bool invalid = false;
    while (wifi_time_ms() - start < PASSWORD_TIMEOUT_MS) {
        uint8_t byte;
        if (uart_rx_one_char(&byte) != 0) {
            kernel_sleep_ms(1);
            continue;
        }
        if (byte == '\r' || byte == '\n') {
            if (!invalid && length >= PASSWORD_MIN) {
                return true;
            }
            ets_printf("WIFI AP_FAIL stage=password\r\n");
            return false;
        }
        if (byte < 32 || byte > 126 || length == PASSWORD_MAX) {
            invalid = true;
        } else {
            password[length++] = byte;
        }
    }
    ets_printf("WIFI AP_FAIL stage=password_timeout\r\n");
    return false;
}

static void wipe_password(uint8_t password[PASSWORD_MAX + 1])
{
    volatile uint8_t *bytes = password;
    for (unsigned i = 0; i <= PASSWORD_MAX; ++i) {
        bytes[i] = 0;
    }
}

#ifdef GAGENTS_WIFI_DIAG
static void report_idle_ram(void)
{
    const uint32_t flags = c3_irq_lock();
    if (idle_ram_disqualified || event_overflow) {
        c3_irq_unlock(flags);
        ets_printf("WIFI AP_FAIL stage=ram_idle\r\n");
        return;
    }

    size_t largest;
    const uint32_t free_bytes = radio_heap_free(&largest);
    c3_irq_unlock(flags);
    ets_printf("WIFI AP_RAM free_bytes=%lu largest_block=%u heap_managed_bytes=%u "
               "rtc_free_bytes=0 rtc_managed_bytes=0 probe_heap_bytes=0\r\n",
               (unsigned long)free_bytes, (unsigned)largest, RADIO_HEAP_BYTES);
}
#endif

static void run_network(void)
{
    dhcps_t *server = dhcps_new();
    struct udp_pcb *echo = udp_new();
    err_t error = ERR_MEM;
    if (server && echo) {
        udp_bind_netif(echo, &netif);
        error = udp_bind(echo, netif_ip_addr4(&netif), UDP_PORT);
        if (error == ERR_OK) {
            udp_recv(echo, udp_receive, NULL);
            dhcps_set_new_lease_cb(server, new_lease, NULL);
            error = dhcps_start(server, &netif, *netif_ip4_addr(&netif));
        }
    }
    if (error != ERR_OK) {
        ets_printf("WIFI AP_FAIL stage=network code=%d\r\n", (int)error);
    } else {
        error = esp_wifi_internal_reg_rxcb(WIFI_IF_AP, receive_wifi);
        if (error == ESP_OK) {
            ets_printf("WIFI AP_READY ssid=%s channel=%u addr=192.168.4.1 mask=255.255.255.0\r\n",
                       SOFTAP_SSID, SOFTAP_CHANNEL);
#ifdef GAGENTS_WIFI_DIAG
            const uint32_t ready_ms = wifi_time_ms();
            bool ram_pending = true;
#endif
            while (handle_events()) {
                network_step();
#ifdef GAGENTS_WIFI_DIAG
                if (ram_pending && wifi_time_ms() - ready_ms >= 1000) {
                    ram_pending = false;
                    report_idle_ram();
                }
#endif
                wifi_sem_take(work, 10);
            }
            esp_wifi_internal_reg_rxcb(WIFI_IF_AP, NULL);
        } else {
            ets_printf("WIFI AP_FAIL stage=rx_callback code=%d\r\n", (int)error);
        }
    }
    if (server) {
        dhcps_stop(server, &netif);
        dhcps_delete(server);
    }
    if (echo) {
        udp_remove(echo);
    }
}

static void softap_task(void)
{
    uint8_t password[PASSWORD_MAX + 1] = {0};
    if (!read_password(password)) {
        wipe_password(password);
        return;
    }

    wifi_time_init();
    event_queue = wifi_queue_create(EVENT_CAPACITY, sizeof(struct ap_event));
    rx_queue = wifi_queue_create(RX_CAPACITY, sizeof(struct rx_frame));
    work = wifi_sem_create(1, 0);
    if (!event_queue || !rx_queue || !work) {
        wipe_password(password);
        wifi_fatal("queue_init", 0);
    }
    bool started = softap_driver_start(password);
    wipe_password(password);
    if (!started) {
        return;
    }

    if (wait_for_start()) {
        lwip_init();
        ip4_addr_t ip, mask;
        IP4_ADDR(&ip, 192, 168, 4, 1);
        IP4_ADDR(&mask, 255, 255, 255, 0);
        if (netif_add(&netif, &ip, &mask, &ip, NULL, interface_init, ethernet_input)) {
            netif_set_default(&netif);
            netif_set_up(&netif);
            netif_set_link_up(&netif);
            run_network();
            netif_remove(&netif);
        } else {
            ets_printf("WIFI AP_FAIL stage=netif\r\n");
        }
    }
    softap_driver_stop();
    struct rx_frame remaining;
    while (wifi_queue_recv(rx_queue, &remaining, 0)) {
        esp_wifi_internal_free_rx_buffer(remaining.driver_buffer);
    }
}

void app_init(void)
{
    c3_irq_init();
    if (!kernel_task_create(softap_task, ap_stack, sizeof(ap_stack))) {
        wifi_fatal("ap_task", 0);
    }
}
