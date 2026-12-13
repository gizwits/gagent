#include "ble.h"
#include "coexist.h"
#include "http.h"
#include "irq.h"
#include "kernel.h"
#include "radio.h"
#include "runtime.h"
#include "wifi_os.h"

#include "dhcpserver/dhcpserver.h"
#include "esp_private/wifi.h"
#include "esp_wifi.h"
#include "lwip/dhcp.h"
#include "lwip/etharp.h"
#include "lwip/init.h"
#include "lwip/timeouts.h"
#include "netif/ethernet.h"

#include <string.h>

#define AP_NAME "PROV_GAGENTS"

enum { AP_CHANNEL = 6, EVENT_CAPACITY = 12, RX_CAPACITY = 8, ETH_MAX = 1514, ETH_HEADER = 14 };
enum { START_TIMEOUT_MS = 3000, CLEAR_TIMEOUT_MS = 3000, CLEAR_DELAY_MS = 50, POLL_MS = 5 };

struct wifi_event {
    int32_t id;
    unsigned reason;
};

struct rx_frame {
    struct netif *netif;
    void *driver_buffer;
    const void *bytes;
    uint16_t length;
};

esp_event_base_t const WIFI_EVENT = "WIFI_EVENT";
static KERNEL_TASK_STACK uint8_t network_stack[8192];
static struct prov_state state;
static struct prov_protocol protocol;
static struct netif sta, ap;
static void *event_queue, *rx_queue, *work;
static bool use_softap, event_overflow, initialized, started, sta_attached, dhcp_running, sta_config_present;
static uint32_t clear_begin;

extern int uart_rx_one_char(uint8_t *);
extern int esp_supplicant_init(void);
extern esp_err_t esp_supplicant_disable_pmk_caching(bool);

_Noreturn void wifi_fatal(const char *stage, int error)
{
    ets_printf("PROV FATAL stage=%s code=%d\r\n", stage, error);
    (void)c3_irq_lock();
    for (;;) {
        __asm__ volatile ("wfi");
    }
}

static bool check(esp_err_t error, const char *stage)
{
    if (error != ESP_OK) {
        ets_printf("PROV ERROR stage=%s code=%d\r\n", stage, (int)error);
    }
    return error == ESP_OK;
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

    struct wifi_event event = {.id = id};
    switch (id) {
    case WIFI_EVENT_STA_DISCONNECTED:
        if (!data || size < sizeof(wifi_event_sta_disconnected_t)) {
            return ESP_ERR_INVALID_ARG;
        }
        event.reason = ((const wifi_event_sta_disconnected_t *)data)->reason;
        break;
    case WIFI_EVENT_STA_START:
    case WIFI_EVENT_STA_STOP:
    case WIFI_EVENT_STA_CONNECTED:
    case WIFI_EVENT_AP_START:
    case WIFI_EVENT_AP_STOP:
    case WIFI_EVENT_AP_STACONNECTED:
    case WIFI_EVENT_AP_STADISCONNECTED:
        break;
    default:
        return ESP_OK;
    }

    const bool queued = wifi_queue_send(event_queue, &event, 0);
    if (!queued) {
        const uint32_t irq = c3_irq_lock();
        event_overflow = true;
        c3_irq_unlock(irq);
    }
    wifi_sem_give(work);
    return queued ? ESP_OK : ESP_ERR_NO_MEM;
}

static bool take_event_overflow(void)
{
    const uint32_t irq = c3_irq_lock();
    const bool overflow = event_overflow;
    event_overflow = false;
    c3_irq_unlock(irq);
    return overflow;
}

static esp_err_t queue_frame(struct netif *netif, void *bytes, uint16_t length, void *driver_buffer)
{
    struct rx_frame frame = {netif, driver_buffer, bytes, length};
    if (length < ETH_HEADER || length > ETH_MAX || !wifi_queue_send(rx_queue, &frame, 0)) {
        esp_wifi_internal_free_rx_buffer(driver_buffer);
    } else {
        wifi_sem_give(work);
    }
    return ESP_OK;
}

static esp_err_t receive_station(void *bytes, uint16_t length, void *driver_buffer)
{
    return queue_frame(&sta, bytes, length, driver_buffer);
}

static esp_err_t receive_softap(void *bytes, uint16_t length, void *driver_buffer)
{
    return queue_frame(&ap, bytes, length, driver_buffer);
}

static err_t transmit(struct netif *netif, struct pbuf *p)
{
    uint8_t frame[ETH_MAX];
    const wifi_interface_t interface = netif == &ap ? WIFI_IF_AP : WIFI_IF_STA;
    if (p->tot_len > sizeof(frame) || pbuf_copy_partial(p, frame, p->tot_len, 0) != p->tot_len) {
        return ERR_BUF;
    }
    return esp_wifi_internal_tx(interface, frame, p->tot_len) == ESP_OK ? ERR_OK : ERR_IF;
}

static err_t init_netif(struct netif *netif)
{
    const bool is_ap = netif == &ap;
    netif->name[0] = is_ap ? 'a' : 's';
    netif->name[1] = 'p';
    netif->hwaddr_len = 6;
    if (esp_wifi_get_mac(is_ap ? WIFI_IF_AP : WIFI_IF_STA, netif->hwaddr) != ESP_OK) {
        return ERR_IF;
    }
    netif->mtu = 1500;
    netif->flags = NETIF_FLAG_BROADCAST | NETIF_FLAG_ETHARP | NETIF_FLAG_ETHERNET;
    netif->output = etharp_output;
    netif->linkoutput = transmit;
    return ERR_OK;
}

static void process_frames(void)
{
    struct rx_frame frame;
    for (unsigned i = 0; i < RX_CAPACITY && wifi_queue_recv(rx_queue, &frame, 0); ++i) {
        const bool active = netif_is_up(frame.netif) && netif_is_link_up(frame.netif);
        struct pbuf *p = active ? pbuf_alloc(PBUF_RAW, frame.length, PBUF_POOL) : NULL;
        const err_t copied = p ? pbuf_take(p, frame.bytes, frame.length) : ERR_MEM;
        esp_wifi_internal_free_rx_buffer(frame.driver_buffer);
        if (p && (copied != ERR_OK || frame.netif->input(p, frame.netif) != ERR_OK)) {
            pbuf_free(p);
        }
    }
}

static bool wait_for_start(void)
{
    const uint32_t begin = wifi_time_ms();
    bool station = false, softap = !use_softap;
    while (!station || !softap) {
        struct wifi_event event;
        const uint32_t elapsed = wifi_time_ms() - begin;
        if (elapsed >= START_TIMEOUT_MS || take_event_overflow() ||
            !wifi_queue_recv(event_queue, &event, START_TIMEOUT_MS - elapsed) ||
            event.id == WIFI_EVENT_STA_STOP || event.id == WIFI_EVENT_AP_STOP) {
            return false;
        }
        station |= event.id == WIFI_EVENT_STA_START;
        softap |= event.id == WIFI_EVENT_AP_START;
    }
    return true;
}

static bool start_wifi(void)
{
    if (!initialized) {
        wifi_init_config_t config = WIFI_INIT_CONFIG_DEFAULT();
        config.nvs_enable = 0;
        if (!check(esp_wifi_init_internal(&config), "wifi_init")) {
            return false;
        }
        if (!check(esp_supplicant_init(), "supplicant_init")) {
            esp_wifi_deinit_internal();
            return false;
        }
        initialized = true;
    }
    if (started) {
        return true;
    }

    const wifi_country_t country = {
        .cc = "01", .schan = 1, .nchan = 11, .max_tx_power = 20,
        .policy = WIFI_COUNTRY_POLICY_MANUAL,
    };
    if (!check(esp_wifi_set_storage(WIFI_STORAGE_RAM), "wifi_storage") ||
        !check(esp_supplicant_disable_pmk_caching(true), "wifi_pmk_cache") ||
        !check(esp_wifi_set_mode(use_softap ? WIFI_MODE_APSTA : WIFI_MODE_STA), "wifi_mode") ||
        !check(esp_wifi_set_country(&country), "wifi_country") ||
        !check(esp_wifi_set_bandwidth(WIFI_IF_STA, WIFI_BW20), "station_bandwidth")) {
        return false;
    }
    if (use_softap) {
        wifi_config_t config = {.ap = {
            .ssid = AP_NAME,
            .ssid_len = sizeof(AP_NAME) - 1,
            .channel = AP_CHANNEL,
            .authmode = WIFI_AUTH_OPEN,
            .max_connection = 1,
            .beacon_interval = 100,
        }};
        if (!check(esp_wifi_set_bandwidth(WIFI_IF_AP, WIFI_BW20), "ap_bandwidth") ||
            !check(esp_wifi_set_config(WIFI_IF_AP, &config), "ap_config")) {
            return false;
        }
    }
    if (!check(esp_wifi_start(), "wifi_start")) {
        return false;
    }
    if (!wait_for_start() || !check(esp_wifi_set_ps(WIFI_PS_NONE), "wifi_ps")) {
        if (!check(esp_wifi_stop(), "wifi_stop")) {
            wifi_fatal("wifi_start_cleanup", 0);
        }
        return false;
    }
    started = true;
    return true;
}

static bool attach_station(void)
{
    if (sta_attached) {
        return true;
    }
    if (!netif_add(&sta, IP4_ADDR_ANY4, IP4_ADDR_ANY4, IP4_ADDR_ANY4, NULL, init_netif, ethernet_input)) {
        return false;
    }
    if (!check(esp_wifi_internal_reg_rxcb(WIFI_IF_STA, receive_station), "station_rx")) {
        netif_remove(&sta);
        return false;
    }
    netif_set_default(&sta);
    sta_attached = true;
    return true;
}

static bool station_start(const struct prov_credentials *credentials)
{
    if (!start_wifi() || !attach_station()) {
        return false;
    }
    wifi_config_t config = {
        .sta = {
            .scan_method = WIFI_FAST_SCAN,
            .channel = use_softap ? AP_CHANNEL : 0,
            .threshold.authmode = WIFI_AUTH_WPA2_PSK,
        },
    };
    memcpy(config.sta.ssid, credentials->ssid, credentials->ssid_len);
    memcpy(config.sta.password, credentials->passphrase, sizeof(config.sta.password));
    sta_config_present = true;
    const esp_err_t error = esp_wifi_set_config(WIFI_IF_STA, &config);
    prov_zero(&config, sizeof(config));
    return check(error, "station_config") && check(esp_wifi_connect_internal(), "station_connect");
}

static void station_clear(void)
{
    if (dhcp_running) {
        dhcp_release_and_stop(&sta);
        dhcp_cleanup(&sta);
        dhcp_running = false;
    }
    if (sta_attached) {
        netif_set_down(&sta);
        netif_set_link_down(&sta);
        netif_set_addr(&sta, IP4_ADDR_ANY4, IP4_ADDR_ANY4, IP4_ADDR_ANY4);
    }
    clear_begin = wifi_time_ms();
    if (started) {
        const esp_err_t error = esp_wifi_disconnect_internal();
        if (error != ESP_ERR_WIFI_NOT_CONNECT) {
            check(error, "station_disconnect");
        }
    }
}

static esp_err_t erase_station_credentials(void)
{
    wifi_config_t config = {0};
    esp_err_t result = esp_wifi_set_config(WIFI_IF_STA, &config);
    if (result == ESP_OK) {
        result = esp_wifi_get_config(WIFI_IF_STA, &config);
    }
    uint8_t remaining = 0;
    for (size_t i = 0; i < sizeof(config.sta.ssid); ++i) {
        remaining |= config.sta.ssid[i];
    }
    for (size_t i = 0; i < sizeof(config.sta.password); ++i) {
        remaining |= config.sta.password[i];
    }
    prov_zero(&config, sizeof(config));
    return result == ESP_OK && remaining ? ESP_ERR_INVALID_STATE : result;
}

static void finish_clear(uint32_t now)
{
    if (state.phase != PROV_RECOVERING) {
        return;
    }
    if (sta_config_present) {
        const uint32_t elapsed = now - clear_begin;
        if (elapsed < CLEAR_DELAY_MS) {
            return;
        }

        // The driver may still finish an asynchronous disconnect. A zero STA
        // config replaces its RAM SSID/password while preserving AP config.
        const esp_err_t error = erase_station_credentials();
        if (error != ESP_OK) {
            if (elapsed >= CLEAR_TIMEOUT_MS) {
                wifi_fatal("station_clear", error);
            }
            return;
        }
        sta_config_present = false;
    }
    prov_state_station_cleared(&state);
    ets_printf("PROV FAILED reason=%u ready=retry\r\n", (unsigned)state.failure);
}

static void station_associated(void)
{
    wifi_ap_record_t access_point;
    const esp_err_t result = esp_wifi_sta_get_ap_info(&access_point);
    const bool supported = result == ESP_OK &&
                           access_point.authmode == WIFI_AUTH_WPA2_PSK &&
                           access_point.pairwise_cipher == WIFI_CIPHER_TYPE_CCMP &&
                           access_point.group_cipher == WIFI_CIPHER_TYPE_CCMP;
    const unsigned channel = supported ? access_point.primary : 0;
    prov_zero(&access_point, sizeof(access_point));
    if (!supported) {
        prov_state_station_failed(&state, PROV_FAILURE_NO_AP);
        return;
    }
    ets_printf("PROV ASSOCIATED channel=%u\r\n", channel);
    prov_state_associated(&state, wifi_time_ms());
    netif_set_up(&sta);
    netif_set_link_up(&sta);
    dhcp_running = dhcp_start(&sta) == ERR_OK;
    if (!dhcp_running) {
        dhcp_cleanup(&sta);
        prov_state_station_failed(&state, PROV_FAILURE_DRIVER);
    }
}

static enum prov_failure disconnect_failure(unsigned reason)
{
    if (state.phase == PROV_ASSOCIATING) {
        switch (reason) {
        case WIFI_REASON_AUTH_EXPIRE:
        case WIFI_REASON_AUTH_FAIL:
        case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
        case WIFI_REASON_HANDSHAKE_TIMEOUT:
        case WIFI_REASON_MIC_FAILURE:
            return PROV_FAILURE_AUTH;
        case WIFI_REASON_NO_AP_FOUND:
        case WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY:
        case WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD:
        case WIFI_REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD:
            return PROV_FAILURE_NO_AP;
        }
    }
    return PROV_FAILURE_LINK_LOST;
}

static void process_events(void)
{
    if (take_event_overflow()) {
        prov_state_station_failed(&state, PROV_FAILURE_DRIVER);
    }
    struct wifi_event event;
    while (wifi_queue_recv(event_queue, &event, 0)) {
        switch (event.id) {
        case WIFI_EVENT_STA_CONNECTED:
            if (state.phase == PROV_ASSOCIATING) {
                station_associated();
            }
            break;
        case WIFI_EVENT_STA_DISCONNECTED:
            ets_printf("PROV STATION_DISCONNECTED reason=%u\r\n", event.reason);
            prov_state_station_failed(&state, disconnect_failure(event.reason));
            break;
        case WIFI_EVENT_STA_STOP:
            started = false;
            prov_state_station_failed(&state, PROV_FAILURE_DRIVER);
            break;
        case WIFI_EVENT_AP_STACONNECTED:
            ets_printf("PROV AP_CLIENT_CONNECTED\r\n");
            break;
        case WIFI_EVENT_AP_STADISCONNECTED:
            ets_printf("PROV AP_CLIENT_DISCONNECTED\r\n");
            break;
        case WIFI_EVENT_AP_STOP:
            wifi_fatal("ap_stopped", 0);
        }
    }
}

static void process_dhcp(void)
{
    if (state.phase != PROV_DHCP || !dhcp_supplied_address(&sta)) {
        return;
    }
    if (!check(esp_wifi_internal_set_sta_ip(), "station_ipv4")) {
        prov_state_station_failed(&state, PROV_FAILURE_DRIVER);
        return;
    }
    const ip4_addr_t *address = netif_ip4_addr(&sta);
    const uint8_t bytes[] = {ip4_addr1(address), ip4_addr2(address), ip4_addr3(address), ip4_addr4(address)};
    prov_state_got_ipv4(&state, bytes);
    if (state.phase == PROV_CONNECTED) {
        ets_printf("PROV DHCP_READY addr=%u.%u.%u.%u\r\n",
                   (unsigned)bytes[0], (unsigned)bytes[1], (unsigned)bytes[2], (unsigned)bytes[3]);
    }
}

static void start_softap(void)
{
    ip4_addr_t address, mask;
    IP4_ADDR(&address, 192, 168, 4, 1);
    IP4_ADDR(&mask, 255, 255, 255, 0);
    if (!start_wifi() ||
        !netif_add(&ap, &address, &mask, &address, NULL, init_netif, ethernet_input)) {
        wifi_fatal("ap_start", 0);
    }
    netif_set_up(&ap);
    netif_set_link_up(&ap);
    dhcps_t *server = dhcps_new();
    if (!server || dhcps_start(server, &ap, address) != ERR_OK ||
        !prov_http_start(&protocol, &ap) ||
        !check(esp_wifi_internal_reg_rxcb(WIFI_IF_AP, receive_softap), "ap_rx")) {
        wifi_fatal("ap_network", 0);
    }
    ets_printf("PROV AP_READY name=" AP_NAME " channel=%u addr=192.168.4.1\r\n", AP_CHANNEL);
}

static void network_task(void)
{
    static const struct prov_station_ops station = {.start = station_start, .clear = station_clear};
    prov_state_init(&state, &station);
    prov_protocol_init(&protocol, &state);
    lwip_init();
    if (use_softap) {
        wifi_radio_init();
        start_softap();
    }
    for (;;) {
        process_events();
        process_frames();
        sys_check_timeouts();
        process_dhcp();
        const uint32_t now = wifi_time_ms();
        finish_clear(now);
        prov_protocol_poll(&protocol, now);
        if (!use_softap) {
            prov_ble_poll(&protocol, now);
        }
        prov_state_poll(&state, now);
        wifi_sem_take(work, POLL_MS);
    }
}

static void start_ble_radio(void)
{
    wifi_radio_init();
    wifi_radio_enable();
    const int coexist_error = provision_coexist_prepare();
    if (coexist_error) {
        wifi_fatal("coexist_prepare", coexist_error);
    }
    c3_radio_start();
}

void app_init(void)
{
    c3_irq_init();
    ets_printf("PROV SELECT a=SoftAP b=BLE\r\n");
    uint8_t choice;
    do {
        if (uart_rx_one_char(&choice) != 0) {
            choice = 0;
            ets_delay_us(1000);
        }
    } while (choice != 'a' && choice != 'b');
    use_softap = choice == 'a';

    event_queue = wifi_queue_create(EVENT_CAPACITY, sizeof(struct wifi_event));
    rx_queue = wifi_queue_create(RX_CAPACITY, sizeof(struct rx_frame));
    work = wifi_sem_create(1, 0);
    if (!event_queue || !rx_queue || !work) {
        wifi_fatal("queues", 0);
    }
    wifi_time_init();
    if (!kernel_task_create(network_task, network_stack, sizeof(network_stack)) ||
        (!use_softap && !prov_ble_start(start_ble_radio))) {
        wifi_fatal("tasks", 0);
    }
}
