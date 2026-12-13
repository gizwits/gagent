#include "wifi_os.h"
#include "irq.h"
#include "kernel.h"
#include "runtime.h"
#ifdef GAGENTS_WIFI_WPA_PROFILE
#include "wpa_profile.h"
#endif

#include "esp_wifi.h"
#include "esp_private/wifi.h"
#include "lwip/dhcp.h"
#include "lwip/dns.h"
#include "lwip/init.h"
#include "lwip/ip4_addr.h"
#include "lwip/timeouts.h"
#include "lwip/udp.h"
#include "netif/ethernet.h"

#include <string.h>

enum { RX_CAPACITY = 8, EVENT_CAPACITY = 12, ETH_MAX = 1514, UDP_PORT = 45550 };
enum { UDP_RETRIES = 3, UDP_RETRY_MS = 2000, UDP_SIZE = 16 };
enum { INPUT_TIMEOUT_MS = 60000, ASSOCIATION_TIMEOUT_MS = 20000, DHCP_TIMEOUT_MS = 20000 };
enum { ASSOCIATION_RETRIES = 3, ASSOCIATION_RETRY_MS = 200 };
enum { DNS_QUERY_TIMEOUT_MS = 3000 };

struct station_event {
    int32_t id;
    unsigned detail;
};

struct rx_frame {
    void *driver_buffer;
    const void *bytes;
    uint16_t size;
};

struct echo {
    uint8_t bytes[UDP_SIZE];
    bool received;
};

static struct {
    ip_addr_t address;
    bool completed;
} dns_result;

esp_event_base_t const WIFI_EVENT = "WIFI_EVENT";
static KERNEL_TASK_STACK uint8_t station_stack[8192];
static void *event_queue, *rx_queue, *work;
static struct netif netif;
static bool event_overflow;
static bool disconnected;
#ifdef GAGENTS_WIFI_DIAG
static bool ram_pending;
static uint32_t dns_ok_ms;
#endif

extern int uart_rx_one_char(uint8_t *);
extern int esp_supplicant_init(void);

_Noreturn void wifi_fatal(const char *stage, int error)
{
    uint32_t flags = c3_irq_lock();
    (void)flags;
    ets_printf("WIFI FAIL stage=%s code=%d\r\n", stage, error);
    for (;;) {
        __asm__ volatile ("wfi");
    }
}

static bool check(int error, const char *stage)
{
    if (error == ESP_OK) {
        return true;
    }
    ets_printf("WIFI FAIL stage=%s code=%d\r\n", stage, error);
    return false;
}

uint32_t sys_now(void)
{
    return wifi_time_ms();
}

int32_t station_event_post(const char *base, int32_t id, void *data, size_t size, uint32_t ticks)
{
    (void)ticks;
    if (base != WIFI_EVENT) {
        return ESP_ERR_INVALID_ARG;
    }
    struct station_event event = {.id = id};
    switch (id) {
    case WIFI_EVENT_SCAN_DONE:
        if (size >= sizeof(wifi_event_sta_scan_done_t)) {
            event.detail = ((const wifi_event_sta_scan_done_t *)data)->status;
        }
        break;
    case WIFI_EVENT_STA_DISCONNECTED:
        if (size >= sizeof(wifi_event_sta_disconnected_t)) {
            event.detail = ((const wifi_event_sta_disconnected_t *)data)->reason;
        }
        break;
    case WIFI_EVENT_STA_START:
    case WIFI_EVENT_STA_CONNECTED:
    case WIFI_EVENT_STA_STOP:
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

static bool events_lost(void)
{
    uint32_t flags = c3_irq_lock();
    bool lost = event_overflow;
    c3_irq_unlock(flags);
    return lost;
}

static bool check_event_queue(const char *stage)
{
    if (events_lost()) {
        ets_printf("WIFI FAIL stage=%s cause=event_queue\r\n", stage);
        return false;
    }
    return true;
}

static esp_err_t receive_wifi(void *bytes, uint16_t length, void *driver_buffer)
{
    struct rx_frame frame = {driver_buffer, bytes, length};
    if (length < 14 || length > ETH_MAX || !wifi_queue_send(rx_queue, &frame, 0)) {
        esp_wifi_internal_free_rx_buffer(driver_buffer);
    } else {
        wifi_sem_give(work);
    }
    // A successful callback always owns and eventually frees the driver's buffer.
    return ESP_OK;
}

static err_t send_wifi(struct netif *interface, struct pbuf *p)
{
    (void)interface;
    uint8_t bytes[ETH_MAX];
    if (p->tot_len > sizeof(bytes) || pbuf_copy_partial(p, bytes, p->tot_len, 0) != p->tot_len) {
        return ERR_BUF;
    }
    // The driver's copying TX entry point releases the caller on return.
    return esp_wifi_internal_tx(WIFI_IF_STA, bytes, p->tot_len) == ESP_OK ? ERR_OK : ERR_IF;
}

static err_t interface_init(struct netif *interface)
{
    interface->name[0] = 'w';
    interface->name[1] = 'f';
    interface->hwaddr_len = 6;
    if (esp_wifi_get_mac(WIFI_IF_STA, interface->hwaddr) != ESP_OK) {
        return ERR_IF;
    }
    interface->mtu = 1500;
    interface->flags = NETIF_FLAG_BROADCAST | NETIF_FLAG_ETHARP | NETIF_FLAG_ETHERNET;
    interface->output = etharp_output;
    interface->linkoutput = send_wifi;
    return ERR_OK;
}

static void network_step(void)
{
    struct station_event event;
    while (wifi_queue_recv(event_queue, &event, 0)) {
        if (event.id == WIFI_EVENT_STA_DISCONNECTED || event.id == WIFI_EVENT_STA_STOP) {
            ets_printf("WIFI DISCONNECTED reason=%u\r\n", event.detail);
            disconnected = true;
        }
    }

    struct rx_frame frame;
    // Return to lwIP's timers even under a sustained RX backlog.
    for (unsigned i = 0; i < RX_CAPACITY && wifi_queue_recv(rx_queue, &frame, 0); ++i) {
        bool active = !disconnected && netif_is_up(&netif);
        struct pbuf *p = active ? pbuf_alloc(PBUF_RAW, frame.size, PBUF_POOL) : NULL;
        err_t copied = p ? pbuf_take(p, frame.bytes, frame.size) : ERR_MEM;
        esp_wifi_internal_free_rx_buffer(frame.driver_buffer);
        if (p && (copied != ERR_OK || netif.input(p, &netif) != ERR_OK)) {
            pbuf_free(p);
        }
    }
    sys_check_timeouts();
}

static bool wait_event(int32_t expected, uint32_t timeout, const char *stage,
                       unsigned *disconnect_reason)
{
    uint32_t start = wifi_time_ms();
    for (;;) {
        if (!check_event_queue(stage)) {
            return false;
        }
        struct station_event event;
        uint32_t elapsed = wifi_time_ms() - start;
        if (elapsed >= timeout || !wifi_queue_recv(event_queue, &event, timeout - elapsed)) {
            break;
        }
        if (!check_event_queue(stage)) {
            return false;
        }
        if (event.id == expected) {
            return check((int)event.detail, stage);
        }
        if (event.id == WIFI_EVENT_STA_DISCONNECTED && disconnect_reason) {
            *disconnect_reason = event.detail;
            return false;
        }
        if (event.id == WIFI_EVENT_STA_DISCONNECTED || event.id == WIFI_EVENT_STA_STOP) {
            disconnected = true;
            ets_printf("WIFI FAIL stage=%s reason=%u\r\n", stage, event.detail);
            return false;
        }
    }
    if (check_event_queue(stage)) {
        ets_printf("WIFI FAIL stage=%s cause=timeout\r\n", stage);
    }
    return false;
}

static bool connect_station(void)
{
    const uint32_t start = wifi_time_ms();
    unsigned reason = UINT32_MAX;
    uint32_t backoff = 0;
    for (unsigned retry = 0; ; ++retry) {
        if (!check_event_queue("association")) {
            return false;
        }
        struct station_event pending;
        while (wifi_queue_recv(event_queue, &pending, 0)) {
            if (!check_event_queue("association")) {
                return false;
            }
            if (pending.id == WIFI_EVENT_STA_STOP) {
                ets_printf("WIFI FAIL stage=association cause=stopped\r\n");
                return false;
            }
            if (pending.id == WIFI_EVENT_STA_CONNECTED) {
                return true;
            }
        }
        if (wifi_time_ms() - start >= ASSOCIATION_TIMEOUT_MS) {
            ets_printf("WIFI FAIL stage=association cause=timeout\r\n");
            return false;
        }
        if (!check_event_queue("association")) {
            return false;
        }
        if (retry) {
            ets_printf("WIFI RETRY stage=association reason=%u attempt=%u backoff_ms=%u\r\n",
                       reason, retry + 1, backoff);
        }
#ifdef GAGENTS_WIFI_WPA_PROFILE
        wifi_wpa_profile_begin_attempt();
#endif
        if (!check(esp_wifi_connect_internal(), "connect")) {
            return false;
        }
        const uint32_t elapsed = wifi_time_ms() - start;
        const uint32_t remaining = elapsed < ASSOCIATION_TIMEOUT_MS ? ASSOCIATION_TIMEOUT_MS - elapsed : 0;
        reason = UINT32_MAX;
        if (wait_event(WIFI_EVENT_STA_CONNECTED, remaining, "association", &reason)) {
            return true;
        }
        if (reason == UINT32_MAX) {
            return false;
        }
        const bool transient = reason == WIFI_REASON_AUTH_EXPIRE || reason == WIFI_REASON_NO_AP_FOUND ||
                               reason == WIFI_REASON_HANDSHAKE_TIMEOUT;
        // Keep a known transient recovery in progress if the driver next returns its generic failure.
        const bool recovery_failed = retry != 0 && reason == WIFI_REASON_CONNECTION_FAIL;
        backoff = ASSOCIATION_RETRY_MS << retry;
        if ((!transient && !recovery_failed) || retry == ASSOCIATION_RETRIES ||
            wifi_time_ms() - start + backoff >= ASSOCIATION_TIMEOUT_MS) {
            ets_printf("WIFI FAIL stage=association reason=%u\r\n", reason);
            return false;
        }
        // The driver ended this attempt. Keep the selected AP and RAM credentials for the next one.
        kernel_sleep_ms(backoff);
    }
}

static size_t input(const char *prompt, uint8_t *bytes, size_t capacity)
{
    ets_printf("WIFI INPUT %s\r\n", prompt);
    uint32_t start = wifi_time_ms();
    size_t length = 0;
    bool invalid = false;
    while (wifi_time_ms() - start < INPUT_TIMEOUT_MS) {
        uint8_t byte;
        if (uart_rx_one_char(&byte) != 0) {
            kernel_sleep_ms(1);
            continue;
        }
        if (byte == '\r' || byte == '\n') {
            if (!length && !invalid) {
                continue;
            }
            return invalid ? 0 : length;
        }
        if (byte < 32 || byte == 127 || length == capacity) {
            invalid = true;
        } else {
            bytes[length++] = byte;
        }
    }
    return 0;
}

static void wipe(uint8_t *bytes, size_t length)
{
    volatile uint8_t *dest = bytes;
    while (length--) {
        *dest++ = 0;
    }
}

static bool scan(uint8_t ssid[33], wifi_config_t *station)
{
    wifi_scan_config_t config = { .ssid = ssid, .scan_type = WIFI_SCAN_TYPE_ACTIVE };
    if (!check(esp_wifi_scan_start(&config, false), "scan_start") ||
        !wait_event(WIFI_EVENT_SCAN_DONE, 12000, "scan", NULL)) {
        return false;
    }
    wifi_ap_record_t ap;
    while (esp_wifi_scan_get_ap_record(&ap) == ESP_OK) {
        if (!strncmp((const char *)ap.ssid, (const char *)ssid, sizeof(station->sta.ssid)) &&
            ap.authmode == WIFI_AUTH_WPA2_PSK && ap.pairwise_cipher == WIFI_CIPHER_TYPE_CCMP &&
            ap.group_cipher == WIFI_CIPHER_TYPE_CCMP) {
            memcpy(station->sta.bssid, ap.bssid, sizeof(ap.bssid));
            station->sta.bssid_set = true;
            station->sta.channel = ap.primary;
            esp_wifi_clear_ap_list();
            ets_printf("WIFI SCAN_FOUND channel=%u rssi=%d\r\n", ap.primary, ap.rssi);
            return true;
        }
    }
    esp_wifi_clear_ap_list();
    ets_printf("WIFI FAIL stage=scan cause=no_matching_ap\r\n");
    return false;
}

static bool run_dhcp(void)
{
    netif_set_up(&netif);
    netif_set_link_up(&netif);
    if (!check(dhcp_start(&netif), "dhcp_start")) {
        return false;
    }
    uint32_t start = wifi_time_ms();
    do {
        network_step();
        if (disconnected || events_lost()) {
            break;
        }
        if (dhcp_supplied_address(&netif)) {
            if (!check(esp_wifi_internal_set_sta_ip(), "station_ip")) {
                return false;
            }
            char address[16], mask[16];
            ets_printf("WIFI IP_READY addr=%s mask=%s\r\n",
                       ip4addr_ntoa_r(netif_ip4_addr(&netif), address, sizeof(address)),
                       ip4addr_ntoa_r(netif_ip4_netmask(&netif), mask, sizeof(mask)));
            return true;
        }
        wifi_sem_take(work, 10);
    } while (wifi_time_ms() - start < DHCP_TIMEOUT_MS);
    ets_printf("WIFI FAIL stage=dhcp cause=%s\r\n",
               disconnected ? "disconnected" : events_lost() ? "event_queue" : "timeout");
    return false;
}

static void udp_receive(void *arg, struct udp_pcb *pcb, struct pbuf *packet,
                        const ip_addr_t *address, uint16_t port)
{
    (void)pcb;
    (void)address;
    (void)port;
    struct echo *echo = arg;
    uint8_t reply[UDP_SIZE];
    if (packet->tot_len == sizeof(reply) &&
        pbuf_copy_partial(packet, reply, sizeof(reply), 0) == sizeof(reply) &&
        !memcmp(reply, echo->bytes, sizeof(reply))) {
        echo->received = true;
    }
    pbuf_free(packet);
}

static void run_echo(const ip4_addr_t *destination)
{
    if (ip4_addr_isany(destination) || ip4_addr_ismulticast(destination) ||
        ip4_addr_isbroadcast(destination, &netif) ||
        ip4_addr_cmp(destination, netif_ip4_addr(&netif)) ||
        !ip4_addr_netcmp(destination, netif_ip4_addr(&netif), netif_ip4_netmask(&netif))) {
        ets_printf("WIFI FAIL stage=udp cause=invalid_peer\r\n");
        return;
    }
    struct udp_pcb *pcb = udp_new();
    if (!pcb || udp_connect(pcb, destination, UDP_PORT) != ERR_OK) {
        if (pcb) {
            udp_remove(pcb);
        }
        ets_printf("WIFI FAIL stage=udp cause=socket\r\n");
        return;
    }
    struct echo echo = { .bytes = {'G', 'A', 'G', 'T'} };
    wifi_random_bytes(echo.bytes + 4, sizeof(echo.bytes) - 4);
    udp_recv(pcb, udp_receive, &echo);
    struct pbuf *request = pbuf_alloc(PBUF_TRANSPORT, sizeof(echo.bytes), PBUF_RAM);
    if (request) {
        memcpy(request->payload, echo.bytes, sizeof(echo.bytes));
        for (unsigned attempt = 0; attempt < UDP_RETRIES && !echo.received && !disconnected; ++attempt) {
            udp_send(pcb, request);
            uint32_t start = wifi_time_ms();
            do {
                network_step();
                if (echo.received || disconnected || events_lost()) {
                    break;
                }
                wifi_sem_take(work, 10);
            } while (wifi_time_ms() - start < UDP_RETRY_MS);
        }
        pbuf_free(request);
    }
    udp_remove(pcb);
    if (echo.received && !disconnected && !events_lost()) {
        ets_printf("WIFI UDP_OK bytes=%u nonce=%02x%02x%02x%02x\r\n",
                   UDP_SIZE, echo.bytes[4], echo.bytes[5], echo.bytes[6], echo.bytes[7]);
    } else {
        ets_printf("WIFI FAIL stage=udp cause=%s\r\n",
                   disconnected ? "disconnected" : events_lost() ? "event_queue" : "no_matching_echo");
    }
}

// dns.c uses udp_sendto and validates the response address and query. Connecting
// its existing PCB also enforces the resolver's source port on receive.
err_t wifi_dns_send_query(struct udp_pcb *pcb, struct pbuf *packet,
                          const ip_addr_t *resolver, uint16_t port)
{
    err_t error = udp_connect(pcb, resolver, port);
    return error == ERR_OK ? udp_send(pcb, packet) : error;
}

static void dns_found(const char *name, const ip_addr_t *address, void *arg)
{
    (void)name;
    (void)arg;
    if (address) {
        dns_result.address = *address;
    }
    dns_result.completed = true;
}

static void run_dns(void)
{
    const ip_addr_t resolver = *dns_getserver(0);
    if (ip_addr_isany_val(resolver)) {
        ets_printf("WIFI FAIL stage=dns cause=no_dhcp_resolver\r\n");
        return;
    }

    ip_addr_t cached;
    err_t error = dns_gethostbyname("example.com", &cached, dns_found, NULL);
    if (error != ERR_INPROGRESS) {
        ets_printf("WIFI FAIL stage=dns cause=query_not_started code=%d\r\n", (int)error);
        return;
    }

    uint32_t start = wifi_time_ms();
    do {
        network_step();
        if (dns_result.completed || disconnected || events_lost()) {
            break;
        }
        wifi_sem_take(work, 10);
    } while (wifi_time_ms() - start < DNS_QUERY_TIMEOUT_MS);

    if (dns_result.completed && !ip_addr_isany_val(dns_result.address) &&
        !disconnected && !events_lost()) {
        char server[16], answer[16];
        ets_printf("WIFI DNS_OK resolver=%s port=53 name=example.com addr=%s\r\n",
                   ipaddr_ntoa_r(&resolver, server, sizeof(server)),
                   ipaddr_ntoa_r(&dns_result.address, answer, sizeof(answer)));
#ifdef GAGENTS_WIFI_DIAG
        dns_ok_ms = wifi_time_ms();
        ram_pending = true;
#endif
    } else {
        ets_printf("WIFI FAIL stage=dns cause=%s\r\n",
                   disconnected ? "disconnected" : events_lost() ? "event_queue" :
                   dns_result.completed ? "no_valid_response" : "timeout");
    }
}

static void station_task(void)
{
    uint8_t ssid[33] = {0};
    uint8_t address[16] = {0};
    ip4_addr_t destination;
    size_t length = input("ssid", ssid, sizeof(ssid) - 1);
    if (!length || !input("mac_ipv4", address, sizeof(address) - 1)) {
        ets_printf("WIFI FAIL stage=input\r\n");
        return;
    }
    const bool use_dns = !strcmp((const char *)address, "dns");
    if (!use_dns && !ip4addr_aton((const char *)address, &destination)) {
        ets_printf("WIFI FAIL stage=input\r\n");
        return;
    }

    wifi_radio_init();
    wifi_time_init();
    event_queue = wifi_queue_create(EVENT_CAPACITY, sizeof(struct station_event));
    rx_queue = wifi_queue_create(RX_CAPACITY, sizeof(struct rx_frame));
    work = wifi_sem_create(1, 0);
    if (!event_queue || !rx_queue || !work) {
        wifi_fatal("queue_init", 0);
    }

    wifi_init_config_t config = WIFI_INIT_CONFIG_DEFAULT();
    const wifi_country_t country = {
        .cc = "01", .schan = 1, .nchan = 11, .max_tx_power = 20,
        .policy = WIFI_COUNTRY_POLICY_MANUAL,
    };
    ets_printf("WIFI DRIVER_INIT\r\n");
    if (!check(esp_wifi_init_internal(&config), "driver_init") ||
        !check(esp_supplicant_init(), "supplicant_init") ||
        !check(esp_wifi_set_storage(WIFI_STORAGE_RAM), "storage") ||
        !check(esp_wifi_set_mode(WIFI_MODE_STA), "mode") ||
        !check(esp_wifi_set_country(&country), "country") ||
        !check(esp_wifi_set_bandwidth(WIFI_IF_STA, WIFI_BW20), "bandwidth") ||
        !check(esp_wifi_start(), "start") || !wait_event(WIFI_EVENT_STA_START, 3000, "start", NULL) ||
        !check(esp_wifi_set_ps(WIFI_PS_NONE), "power")) {
        return;
    }
    ets_printf("WIFI DRIVER_READY\r\n");

    wifi_config_t station = { .sta.threshold.authmode = WIFI_AUTH_WPA2_PSK };
    memcpy(station.sta.ssid, ssid, length);
    if (!scan(ssid, &station)) {
        return;
    }
    length = input("password", station.sta.password, 63);
    if (length < 8) {
        wipe(station.sta.password, sizeof(station.sta.password));
        ets_printf("WIFI FAIL stage=password\r\n");
        return;
    }
    int rc = esp_wifi_set_config(WIFI_IF_STA, &station);
    wipe(station.sta.password, sizeof(station.sta.password));
    if (!check(rc, "station_config")) {
        return;
    }

    lwip_init();
    if (!netif_add(&netif, IP4_ADDR_ANY4, IP4_ADDR_ANY4, IP4_ADDR_ANY4, NULL, interface_init,
                   ethernet_input)) {
        ets_printf("WIFI FAIL stage=netif\r\n");
        return;
    }
    netif_set_default(&netif);
    if (!check(esp_wifi_internal_reg_rxcb(WIFI_IF_STA, receive_wifi), "rx_callback") ||
        !connect_station()) {
        goto done;
    }
    network_step();
    if (!check_event_queue("association")) {
        goto done;
    }
    if (disconnected) {
        ets_printf("WIFI FAIL stage=association cause=disconnected\r\n");
        goto done;
    }
    ets_printf("WIFI ASSOCIATED\r\n");
    if (run_dhcp()) {
        if (use_dns) {
            run_dns();
#ifdef GAGENTS_WIFI_WPA_PROFILE
            wifi_wpa_profile_report();
#endif
        } else {
            run_echo(&destination);
        }
        while (!disconnected && !events_lost()) {
            network_step();
#ifdef GAGENTS_WIFI_DIAG
            if (ram_pending && !disconnected && !events_lost() &&
                wifi_time_ms() - dns_ok_ms >= 1000) {
                size_t largest;
                uint32_t free_bytes = radio_heap_free(&largest);
                ram_pending = false;
                ets_printf("WIFI RAM free_bytes=%lu largest_block=%u heap_managed_bytes=%u "
                           "rtc_free_bytes=0 rtc_managed_bytes=0 probe_heap_bytes=0\r\n",
                           (unsigned long)free_bytes, (unsigned)largest, RADIO_HEAP_BYTES);
            }
#endif
            wifi_sem_take(work, 10);
        }
    }
done:
    esp_wifi_internal_reg_rxcb(WIFI_IF_STA, NULL);
    disconnected = true;
    network_step();
    dhcp_stop(&netif);
    dhcp_cleanup(&netif);
    netif_remove(&netif);
}

void app_init(void)
{
    c3_irq_init();
    if (!kernel_task_create(station_task, station_stack, sizeof(station_stack))) {
        wifi_fatal("station_task", 0);
    }
}
