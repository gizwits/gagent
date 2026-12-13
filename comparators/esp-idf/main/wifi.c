#include <errno.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "driver/uart.h"
#include "esp_check.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_random.h"
#if CONFIG_GAGENTS_WIFI_DIAGNOSTICS
#include "esp_heap_caps.h"
#include "esp_rom_sys.h"
#endif
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "lwip/dns.h"
#include "lwip/sockets.h"
#include "lwip/tcpip.h"
#include "lwip/udp.h"

enum {
    STARTED = 1, SCANNED = 2, ASSOCIATED = 4, IP_READY = 8, DISCONNECTED = 16,
    DNS_FINISHED = 32, STA_STOPPED = 64,
};
enum { UDP_PORT = 45550 };
static EventGroupHandle_t events;
static ip_addr_t dns_answer;
static err_t dns_start_status;
#if CONFIG_IDF_TARGET_ESP32C2
static atomic_uint disconnect_reason;
#endif

static void station_event(void *context, esp_event_base_t base, int32_t id, void *data)
{
    (void)context;
    if (base == WIFI_EVENT) {
        switch (id) {
        case WIFI_EVENT_STA_START:
            xEventGroupSetBits(events, STARTED);
            break;
        case WIFI_EVENT_SCAN_DONE:
            xEventGroupSetBits(events, SCANNED);
            break;
        case WIFI_EVENT_STA_CONNECTED:
            puts("WIFI ASSOCIATED");
            xEventGroupSetBits(events, ASSOCIATED);
            break;
        case WIFI_EVENT_STA_DISCONNECTED: {
            unsigned reason = ((wifi_event_sta_disconnected_t *)data)->reason;
#if CONFIG_IDF_TARGET_ESP32C2
            atomic_store_explicit(&disconnect_reason, reason, memory_order_relaxed);
#endif
            printf("WIFI DISCONNECTED reason=%u\n", reason);
            xEventGroupSetBits(events, DISCONNECTED);
            break;
        }
#if CONFIG_IDF_TARGET_ESP32C2
        case WIFI_EVENT_STA_STOP:
            xEventGroupSetBits(events, STA_STOPPED);
            break;
#endif
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *event = data;
        printf("WIFI IP_READY addr=" IPSTR " mask=" IPSTR "\n",
               IP2STR(&event->ip_info.ip), IP2STR(&event->ip_info.netmask));
        xEventGroupSetBits(events, IP_READY);
    }
}

static bool wait_for(EventBits_t flag, uint32_t milliseconds, const char *stage)
{
    EventBits_t observed = xEventGroupWaitBits(events, flag | DISCONNECTED, pdFALSE,
                                              pdFALSE, pdMS_TO_TICKS(milliseconds));
    if ((observed & (flag | DISCONNECTED)) == flag) {
        return true;
    }
    printf("WIFI FAIL stage=%s cause=%s\n", stage,
           observed & DISCONNECTED ? "disconnected" : "timeout");
    return false;
}

static size_t input(const char *prompt, uint8_t *value, size_t capacity)
{
    puts(prompt);
    fflush(stdout);
    size_t length = 0;
    for (;;) {
        uint8_t byte;
        if (uart_read_bytes(UART_NUM_0, &byte, 1, pdMS_TO_TICKS(60000)) != 1) {
            return 0;
        }
        if (byte == '\r' || byte == '\n') {
            if (length) {
                return length <= capacity ? length : 0;
            }
            continue;
        }
        if (length < capacity) {
            value[length] = byte;
        }
        if (length <= capacity) {
            ++length;
        }
    }
}

static void clear_password(uint8_t *bytes, size_t length)
{
    volatile uint8_t *cursor = bytes;
    while (length--) {
        *cursor++ = 0;
    }
}

static bool check(esp_err_t error, const char *stage)
{
    if (error == ESP_OK) {
        return true;
    }
    printf("WIFI FAIL stage=%s code=%d\n", stage, error);
    return false;
}

#if CONFIG_IDF_TARGET_ESP32C2
static bool connect_station(void)
{
    const TickType_t budget = pdMS_TO_TICKS(20000);
    const TickType_t start = xTaskGetTickCount();
    const EventBits_t outcome = ASSOCIATED | DISCONNECTED | STA_STOPPED;

    for (unsigned attempt = 1; ; ++attempt) {
        if (!check(esp_wifi_connect(), "connect")) {
            return false;
        }
        TickType_t elapsed = xTaskGetTickCount() - start;
        if (elapsed >= budget) {
            break;
        }
        EventBits_t bits = xEventGroupWaitBits(events, outcome, pdTRUE, pdFALSE, budget - elapsed);
        if (bits & STA_STOPPED) {
            puts("WIFI FAIL stage=association cause=stopped");
            return false;
        }
        if ((bits & (ASSOCIATED | DISCONNECTED)) == ASSOCIATED) {
            return true;
        }
        if (!(bits & DISCONNECTED)) {
            break;
        }
        unsigned reason = atomic_load_explicit(&disconnect_reason, memory_order_relaxed);
        if (attempt > 3 ||
            (reason != WIFI_REASON_AUTH_EXPIRE && reason != WIFI_REASON_NO_AP_FOUND &&
             reason != WIFI_REASON_HANDSHAKE_TIMEOUT &&
             (attempt == 1 || reason != WIFI_REASON_CONNECTION_FAIL))) {
            printf("WIFI FAIL stage=association cause=disconnected reason=%u\n", reason);
            return false;
        }
        unsigned backoff = 200u << (attempt - 1);
        if (xTaskGetTickCount() - start + pdMS_TO_TICKS(backoff) >= budget) {
            break;
        }
        if (xEventGroupWaitBits(events, STA_STOPPED, pdTRUE, pdFALSE, pdMS_TO_TICKS(backoff)) &
            STA_STOPPED) {
            puts("WIFI FAIL stage=association cause=stopped");
            return false;
        }
        if (xTaskGetTickCount() - start >= budget) {
            break;
        }
        printf("WIFI RETRY stage=association reason=%u attempt=%u backoff_ms=%u\n",
               reason, attempt + 1, backoff);
    }
    puts("WIFI FAIL stage=association cause=timeout");
    return false;
}
#endif

static bool scan(uint8_t ssid[33], wifi_config_t *station)
{
    wifi_scan_config_t scan_config = {
        .ssid = ssid,
        .scan_type = WIFI_SCAN_TYPE_ACTIVE,
    };
    if (!check(esp_wifi_scan_start(&scan_config, false), "scan_start") ||
        !wait_for(SCANNED, 12000, "scan")) {
        return false;
    }
    wifi_ap_record_t ap;
    while (esp_wifi_scan_get_ap_record(&ap) == ESP_OK) {
        if (!strncmp((const char *)ap.ssid, (const char *)station->sta.ssid,
                     sizeof(station->sta.ssid)) &&
            ap.authmode == WIFI_AUTH_WPA2_PSK && ap.pairwise_cipher == WIFI_CIPHER_TYPE_CCMP &&
            ap.group_cipher == WIFI_CIPHER_TYPE_CCMP) {
            station->sta.bssid_set = true;
            memcpy(station->sta.bssid, ap.bssid, sizeof(ap.bssid));
            station->sta.channel = ap.primary;
            esp_wifi_clear_ap_list();
            printf("WIFI SCAN_FOUND channel=%u rssi=%d\n", ap.primary, ap.rssi);
            return true;
        }
    }
    esp_wifi_clear_ap_list();
    puts("WIFI FAIL stage=scan cause=no_matching_ap");
    return false;
}

static void udp_echo(esp_netif_t *netif, struct in_addr destination)
{
    esp_netif_ip_info_t ip;
    if (esp_netif_get_ip_info(netif, &ip) != ESP_OK ||
        (ip.ip.addr & ip.netmask.addr) != (destination.s_addr & ip.netmask.addr)) {
        puts("WIFI FAIL stage=udp cause=peer_outside_subnet");
        return;
    }
    int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (fd < 0) {
        printf("WIFI FAIL stage=udp_socket errno=%d\n", errno);
        return;
    }
    struct sockaddr_in peer = { .sin_family = AF_INET, .sin_addr = destination,
                               .sin_port = htons(UDP_PORT) };
    struct timeval timeout = { .tv_sec = 2 };
    uint8_t request[16] = { 'G', 'A', 'G', 'T' };
    uint8_t reply[sizeof(request) + 1];
    esp_fill_random(request + 4, sizeof(request) - 4);
    bool ok = setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) == 0 &&
              connect(fd, (const struct sockaddr *)&peer, sizeof(peer)) == 0;
    for (unsigned attempt = 0; ok && attempt < 3; ++attempt) {
        if (send(fd, request, sizeof(request), 0) == sizeof(request) &&
            recv(fd, reply, sizeof(reply), 0) == sizeof(request) &&
            memcmp(request, reply, sizeof(request)) == 0) {
            printf("WIFI UDP_OK bytes=%u nonce=%02x%02x%02x%02x\n",
                   (unsigned)sizeof(request), request[4], request[5], request[6], request[7]);
            close(fd);
            return;
        }
    }
    puts("WIFI FAIL stage=udp cause=no_matching_echo");
    close(fd);
}

// Only dns.c uses this entry point. Its existing PCB also checks the source port.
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
        dns_answer = *address;
    }
    xEventGroupSetBits(events, DNS_FINISHED);
}

static void dns_start(void *arg)
{
    (void)arg;
    ip_addr_t cached;
    dns_start_status = dns_gethostbyname("example.com", &cached, dns_found, NULL);
    if (dns_start_status != ERR_INPROGRESS) {
        xEventGroupSetBits(events, DNS_FINISHED);
    }
}

static bool dns_query(esp_netif_t *netif)
{
    esp_netif_dns_info_t resolver;
    if (esp_netif_get_dns_info(netif, ESP_NETIF_DNS_MAIN, &resolver) != ESP_OK ||
        resolver.ip.type != ESP_IPADDR_TYPE_V4 || !resolver.ip.u_addr.ip4.addr) {
        puts("WIFI FAIL stage=dns cause=no_dhcp_resolver");
        return false;
    }
    err_t error = tcpip_callback(dns_start, NULL);
    if (error != ERR_OK) {
        printf("WIFI FAIL stage=dns cause=query_not_started code=%d\n", (int)error);
        return false;
    }
    if (!wait_for(DNS_FINISHED, 3000, "dns")) {
        return false;
    }
    if (dns_start_status != ERR_INPROGRESS) {
        printf("WIFI FAIL stage=dns cause=query_not_started code=%d\n", (int)dns_start_status);
        return false;
    }
    if (ip_addr_isany_val(dns_answer)) {
        puts("WIFI FAIL stage=dns cause=no_valid_response");
        return false;
    }
    char answer[16];
    printf("WIFI DNS_OK resolver=" IPSTR " port=53 name=example.com addr=%s\n",
           IP2STR(&resolver.ip.u_addr.ip4), ipaddr_ntoa_r(&dns_answer, answer, sizeof(answer)));
    fflush(stdout);
    return true;
}

static void keep_connected(void)
{
#if CONFIG_GAGENTS_WIFI_DIAGNOSTICS
    vTaskDelay(pdMS_TO_TICKS(1000));
    if (xEventGroupGetBits(events) & DISCONNECTED) {
        puts("WIFI FAIL stage=ram cause=disconnected");
        return;
    }
    const uint32_t caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    const uint32_t rtc_caps = caps | MALLOC_CAP_RTCRAM;
    multi_heap_info_t heap;
    heap_caps_get_info(&heap, caps);
    size_t total = heap_caps_get_total_size(caps);
    size_t rtc_free = heap_caps_get_free_size(rtc_caps);
    size_t rtc_total = heap_caps_get_total_size(rtc_caps);
    esp_rom_printf("WIFI RAM free_bytes=%u largest_block=%u heap_managed_bytes=%u "
                   "rtc_free_bytes=%u rtc_managed_bytes=%u probe_heap_bytes=0\r\n",
                   (unsigned)heap.total_free_bytes, (unsigned)heap.largest_free_block,
                   (unsigned)total, (unsigned)rtc_free, (unsigned)rtc_total);
#endif
    xEventGroupWaitBits(events, DISCONNECTED, pdFALSE, pdFALSE, portMAX_DELAY);
}

void app_main(void)
{
    if (!check(uart_driver_install(UART_NUM_0, 256, 0, 0, NULL, 0), "uart")) {
        return;
    }
    wifi_config_t station = { .sta.threshold.authmode = WIFI_AUTH_WPA2_PSK };
    uint8_t ssid[sizeof(station.sta.ssid) + 1] = {0};
    uint8_t address[16] = {0};
    struct in_addr destination;
    size_t length = input("WIFI INPUT ssid", ssid, sizeof(ssid) - 1);
    if (!length || !input("WIFI INPUT mac_ipv4", address, sizeof(address) - 1)) {
        puts("WIFI FAIL stage=input");
        return;
    }
    const bool use_dns = !strcmp((const char *)address, "dns");
    if (!use_dns && inet_pton(AF_INET, (const char *)address, &destination) != 1) {
        puts("WIFI FAIL stage=input");
        return;
    }
    memcpy(station.sta.ssid, ssid, length);
    events = xEventGroupCreate();
    esp_netif_t *netif;
    wifi_init_config_t config = WIFI_INIT_CONFIG_DEFAULT();
    config.nvs_enable = false;
    const wifi_country_t country = {
        .cc = "01", .schan = 1, .nchan = 11, .max_tx_power = 20,
        .policy = WIFI_COUNTRY_POLICY_MANUAL,
    };
    if (!events || !check(esp_netif_init(), "netif") ||
        !check(esp_event_loop_create_default(), "event_loop") ||
        !(netif = esp_netif_create_default_wifi_sta()) ||
        !check(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, station_event, NULL),
               "wifi_events") ||
        !check(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, station_event, NULL),
               "ip_events") ||
        !check(esp_wifi_init(&config), "init") ||
        !check(esp_wifi_set_storage(WIFI_STORAGE_RAM), "storage") ||
        !check(esp_wifi_set_mode(WIFI_MODE_STA), "mode") ||
        !check(esp_wifi_set_country(&country), "country") ||
        !check(esp_wifi_set_bandwidth(WIFI_IF_STA, WIFI_BW20), "bandwidth") ||
        !check(esp_wifi_start(), "start") || !wait_for(STARTED, 3000, "start") ||
        !check(esp_wifi_set_ps(WIFI_PS_NONE), "power")) {
        return;
    }
    puts("WIFI DRIVER_READY");
    fflush(stdout);
    if (!scan(ssid, &station)) {
        return;
    }
    length = input("WIFI INPUT password", station.sta.password, 63);
    if (length < 8) {
        clear_password(station.sta.password, sizeof(station.sta.password));
        puts("WIFI FAIL stage=password");
        return;
    }
    esp_err_t rc = esp_wifi_set_config(WIFI_IF_STA, &station);
    clear_password(station.sta.password, sizeof(station.sta.password));
    if (check(rc, "station_config") &&
#if CONFIG_IDF_TARGET_ESP32C2
        connect_station() &&
#else
        check(esp_wifi_connect(), "connect") && wait_for(ASSOCIATED, 20000, "association") &&
#endif
        wait_for(IP_READY, 20000, "dhcp")) {
        if (use_dns) {
            if (dns_query(netif)) {
                keep_connected();
            }
        } else {
            udp_echo(netif, destination);
        }
    }
}
