/* AP initialization follows ESP-IDF v6.0.1's getting_started/softAP example (CC0). */
#include <errno.h>
#include <stdio.h>

#include "driver/uart.h"
#include "esp_event.h"
#include "esp_netif.h"
#if CONFIG_GAGENTS_WIFI_DIAGNOSTICS
#include "esp_heap_caps.h"
#include "esp_rom_sys.h"
#endif
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "lwip/sockets.h"

#if CONFIG_IDF_TARGET_ESP32C2
#include <string.h>

#include "esp_mac.h"

#define AP_SSID "GAgents-C2-AP"
#else
#define AP_SSID "GAgents-C3-AP"
#endif

enum {
    AP_STARTED = 1,
#if CONFIG_GAGENTS_WIFI_DIAGNOSTICS
    AP_CLIENT_JOINED = 2,
#endif
    AP_CHANNEL = 6,
    UDP_PORT = 45550,
    NONCE_BYTES = 16,
    PASSWORD_MIN = 8,
    PASSWORD_MAX = 63,
};

static bool check(esp_err_t result, const char *stage)
{
    if (result == ESP_OK) {
        return true;
    }
    printf("WIFI AP_FAIL stage=%s code=%d\n", stage, result);
    return false;
}

static bool read_password(uint8_t password[PASSWORD_MAX + 1])
{
    size_t length = 0;
    bool valid = true;
    puts("WIFI AP_INPUT password");
    fflush(stdout);
    for (;;) {
        uint8_t byte;
        if (uart_read_bytes(UART_NUM_0, &byte, 1, pdMS_TO_TICKS(60000)) != 1) {
            return false;
        }
        if (byte == '\r' || byte == '\n') {
            return valid && length >= PASSWORD_MIN;
        }
        if (byte < 0x20 || byte > 0x7e || length == PASSWORD_MAX) {
            valid = false;
        } else if (valid) {
            password[length++] = byte;
        }
    }
}

static void clear_password(uint8_t *password, size_t capacity)
{
    volatile uint8_t *cursor = password;
    while (capacity--) {
        *cursor++ = 0;
    }
}

static void wifi_event(void *context, esp_event_base_t base, int32_t id, void *data)
{
    (void)base;
    switch (id) {
    case WIFI_EVENT_AP_START:
        xEventGroupSetBits(context, AP_STARTED);
        break;
    case WIFI_EVENT_AP_STACONNECTED: {
        const wifi_event_ap_staconnected_t *event = data;
#if CONFIG_GAGENTS_WIFI_DIAGNOSTICS
        xEventGroupSetBits(context, AP_CLIENT_JOINED);
#endif
        printf("WIFI AP_CLIENT_CONNECTED aid=%u\n", event->aid);
        break;
    }
#if CONFIG_IDF_TARGET_ESP32C2
    case WIFI_EVENT_AP_STADISCONNECTED:
        puts("WIFI AP_CLIENT_DISCONNECTED");
        break;
#endif
    default:
        break;
    }
}

static void lease_event(void *context, esp_event_base_t base, int32_t id, void *data)
{
    (void)base;
    (void)id;
    const ip_event_assigned_ip_to_client_t *event = data;
    if (event->esp_netif == context) {
        printf("WIFI AP_LEASE addr=" IPSTR "\n", IP2STR(&event->ip));
    }
}

static bool configure_ap(void)
{
    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    init.nvs_enable = false;
    const wifi_country_t country = {
        .cc = "01", .schan = 1, .nchan = 11, .max_tx_power = 20,
        .policy = WIFI_COUNTRY_POLICY_MANUAL,
    };
    if (!check(esp_wifi_init(&init), "init") ||
        !check(esp_wifi_set_storage(WIFI_STORAGE_RAM), "storage") ||
        !check(esp_wifi_set_mode(WIFI_MODE_AP), "mode") ||
        !check(esp_wifi_set_country(&country), "country") ||
        !check(esp_wifi_set_protocol(WIFI_IF_AP, WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G |
                                    WIFI_PROTOCOL_11N), "protocol") ||
        !check(esp_wifi_set_bandwidth(WIFI_IF_AP, WIFI_BW20), "bandwidth")) {
        return false;
    }

    wifi_config_t config = {
        .ap = {
            .ssid = AP_SSID,
            .ssid_len = sizeof(AP_SSID) - 1,
            .channel = AP_CHANNEL,
            .authmode = WIFI_AUTH_WPA2_PSK,
            .max_connection = 1,
            .beacon_interval = 100,
            .pairwise_cipher = WIFI_CIPHER_TYPE_CCMP,
            .pmf_cfg = { .capable = true, .required = false },
        },
    };
    if (!read_password(config.ap.password)) {
        clear_password(config.ap.password, sizeof(config.ap.password));
        puts("WIFI AP_FAIL stage=password");
        return false;
    }
    esp_err_t result = esp_wifi_set_config(WIFI_IF_AP, &config);
    clear_password(config.ap.password, sizeof(config.ap.password));
    return check(result, "ap_config");
}

static void echo_udp(int fd, const esp_netif_ip_info_t *ip)
{
    static const char hex[] = "0123456789abcdef";
    for (;;) {
        struct sockaddr_in peer;
        socklen_t peer_length = sizeof(peer);
        uint8_t request[NONCE_BYTES + 1];
        int received = recvfrom(fd, request, sizeof(request), 0,
                                (struct sockaddr *)&peer, &peer_length);
        if (received < 0) {
            printf("WIFI AP_FAIL stage=udp_receive code=%d\n", errno);
            return;
        }
        if (received != NONCE_BYTES || peer.sin_family != AF_INET ||
            (peer.sin_addr.s_addr & ip->netmask.addr) != (ip->ip.addr & ip->netmask.addr)) {
            continue;
        }
        if (sendto(fd, request, NONCE_BYTES, 0, (const struct sockaddr *)&peer,
                   peer_length) != NONCE_BYTES) {
            printf("WIFI AP_FAIL stage=udp_send code=%d\n", errno);
            continue;
        }

        char nonce[2 * NONCE_BYTES + 1];
        for (size_t i = 0; i < NONCE_BYTES; ++i) {
            nonce[2 * i] = hex[request[i] >> 4];
            nonce[2 * i + 1] = hex[request[i] & 0xf];
        }
        nonce[2 * NONCE_BYTES] = '\0';
        char address[INET_ADDRSTRLEN];
        if (inet_ntop(AF_INET, &peer.sin_addr, address, sizeof(address))) {
            printf("WIFI AP_UDP_OK peer=%s:%u bytes=%u nonce=%s\n",
                   address, ntohs(peer.sin_port), NONCE_BYTES, nonce);
        }
    }
}

#if CONFIG_IDF_TARGET_ESP32C2
static bool report_ap_bssid(esp_netif_t *netif)
{
    uint8_t bssid[6];
    uint8_t netif_mac[6];
    if (!check(esp_wifi_get_mac(WIFI_IF_AP, bssid), "ap_mac") ||
        !check(esp_netif_get_mac(netif, netif_mac), "netif_mac")) {
        return false;
    }
    if (memcmp(bssid, netif_mac, sizeof(bssid)) != 0) {
        puts("WIFI AP_FAIL stage=bssid_mismatch");
        return false;
    }
    printf("WIFI AP_BSSID bssid=" MACSTR "\n", MAC2STR(bssid));
    return true;
}
#endif

#if CONFIG_GAGENTS_WIFI_DIAGNOSTICS
static void report_idle_ram(EventGroupHandle_t events)
{
    // Keep the event bit set even if the station disconnects before the sample.
    if (!(xEventGroupWaitBits(events, AP_CLIENT_JOINED, pdFALSE, pdFALSE,
                              pdMS_TO_TICKS(1000)) & AP_CLIENT_JOINED)) {
        const uint32_t caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
        const uint32_t rtc_caps = caps | MALLOC_CAP_RTCRAM;
        multi_heap_info_t heap;
        heap_caps_get_info(&heap, caps);
        size_t total = heap_caps_get_total_size(caps);
        size_t rtc_free = heap_caps_get_free_size(rtc_caps);
        size_t rtc_total = heap_caps_get_total_size(rtc_caps);
        if (!(xEventGroupGetBits(events) & AP_CLIENT_JOINED)) {
            esp_rom_printf("WIFI AP_RAM free_bytes=%u largest_block=%u heap_managed_bytes=%u "
                           "rtc_free_bytes=%u rtc_managed_bytes=%u probe_heap_bytes=0\r\n",
                           (unsigned)heap.total_free_bytes, (unsigned)heap.largest_free_block,
                           (unsigned)total, (unsigned)rtc_free, (unsigned)rtc_total);
            return;
        }
    }
    puts("WIFI AP_FAIL stage=ram cause=client_connected");
}
#endif

static void run_udp_server(esp_netif_t *netif, EventGroupHandle_t events)
{
#if !CONFIG_GAGENTS_WIFI_DIAGNOSTICS
    (void)events;
#endif
    esp_netif_dhcp_status_t dhcp;
    esp_netif_ip_info_t ip;
    if (!check(esp_netif_get_ip_info(netif, &ip), "ap_ip") ||
        !check(esp_netif_dhcps_get_status(netif, &dhcp), "dhcp_status")) {
        return;
    }
    if (!esp_netif_is_netif_up(netif) || dhcp != ESP_NETIF_DHCP_STARTED ||
        ip.ip.addr != ESP_IP4TOADDR(192, 168, 4, 1) ||
        ip.netmask.addr != ESP_IP4TOADDR(255, 255, 255, 0)) {
        puts("WIFI AP_FAIL stage=netif_ready");
        return;
    }

    int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (fd < 0) {
        printf("WIFI AP_FAIL stage=udp_socket code=%d\n", errno);
        return;
    }
    const struct sockaddr_in local = {
        .sin_family = AF_INET, .sin_port = htons(UDP_PORT), .sin_addr.s_addr = ip.ip.addr,
    };
    if (bind(fd, (const struct sockaddr *)&local, sizeof(local)) == 0) {
#if CONFIG_IDF_TARGET_ESP32C2
        if (!report_ap_bssid(netif)) {
            close(fd);
            return;
        }
#endif
        printf("WIFI AP_READY ssid=%s channel=%u addr=" IPSTR " mask=" IPSTR "\n",
               AP_SSID, AP_CHANNEL, IP2STR(&ip.ip), IP2STR(&ip.netmask));
#if CONFIG_GAGENTS_WIFI_DIAGNOSTICS
        fflush(stdout);
        report_idle_ram(events);
#endif
        echo_udp(fd, &ip);
    } else {
        printf("WIFI AP_FAIL stage=udp_bind code=%d\n", errno);
    }
    close(fd);
}

void app_main(void)
{
    if (!check(uart_driver_install(UART_NUM_0, 256, 0, 0, NULL, 0), "uart") ||
        !check(esp_netif_init(), "netif") ||
        !check(esp_event_loop_create_default(), "event_loop")) {
        return;
    }
    esp_netif_t *netif = esp_netif_create_default_wifi_ap();
    EventGroupHandle_t events = xEventGroupCreate();
    if (!netif || !events) {
        puts("WIFI AP_FAIL stage=resources");
        return;
    }
    if (!check(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event, events),
               "wifi_events") ||
        !check(esp_event_handler_register(IP_EVENT, IP_EVENT_ASSIGNED_IP_TO_CLIENT,
                                         lease_event, netif), "ip_events") ||
        !configure_ap() || !check(esp_wifi_start(), "start")) {
        return;
    }
    if (!(xEventGroupWaitBits(events, AP_STARTED, pdFALSE, pdFALSE, pdMS_TO_TICKS(3000)) &
          AP_STARTED)) {
        puts("WIFI AP_FAIL stage=ap_start_timeout");
        return;
    }
    run_udp_server(netif, events);
}
