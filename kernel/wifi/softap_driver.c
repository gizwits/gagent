#include "softap_driver.h"
#include "runtime.h"
#include "wifi_os.h"

#include "esp_wifi.h"
#include "esp_private/wifi.h"

#include <stdarg.h>
#include <string.h>

#ifdef GAGENTS_WIFI_C2
#include "utils/common.h"
#include "common/ieee802_11_defs.h"
#include "common/sae.h"
#include "ap/wpa_auth.h"
#include "ap/wpa_auth_i.h"
#include "ap/hostapd.h"
#endif

extern int esp_supplicant_init(void);
extern int esp_supplicant_deinit(void);

static bool driver_initialized;
static bool supplicant_initialized;
static bool driver_started;

// The pinned authenticator uses snprintf only to copy its RAM passphrase.
int __wrap_snprintf(char *buffer, size_t capacity, const char *format, ...)
{
    if (strcmp(format, "%s")) {
        wifi_fatal("ap_driver_format", 0);
    }
    va_list args;
    va_start(args, format);
    uint8_t *password = va_arg(args, uint8_t *);
    va_end(args);
    return (int)strlcpy(buffer, (const char *)password, capacity);
}

static bool check(esp_err_t result, const char *operation)
{
    if (result == ESP_OK) {
        return true;
    }
    ets_printf("WIFI FAIL stage=%s code=%d\r\n", operation, result);
    return false;
}

static void wipe_password(uint8_t password[64])
{
    volatile uint8_t *bytes = password;
    for (unsigned i = 0; i < 64; ++i) {
        bytes[i] = 0;
    }
}

#ifdef GAGENTS_WIFI_C2
bool softap_driver_check_bssid(const uint8_t netif_mac[6])
{
    uint8_t ap_mac[ETH_ALEN];
    const struct hostapd_data *hostapd = hostapd_get_hapd_data();
    if (esp_wifi_get_mac(WIFI_IF_AP, ap_mac) != ESP_OK || !hostapd || !hostapd->wpa_auth ||
        memcmp(ap_mac, hostapd->wpa_auth->addr, sizeof(ap_mac)) ||
        memcmp(ap_mac, netif_mac, sizeof(ap_mac))) {
        ets_printf("WIFI AP_FAIL stage=bssid\r\n");
        return false;
    }
    ets_printf("WIFI AP_BSSID bssid=%02x:%02x:%02x:%02x:%02x:%02x\r\n",
               ap_mac[0], ap_mac[1], ap_mac[2], ap_mac[3], ap_mac[4], ap_mac[5]);
    return true;
}
#endif

void softap_driver_stop(void)
{
    if (driver_started) {
        if (!check(esp_wifi_stop(), "ap_stop")) {
            return;
        }
        driver_started = false;
    }
    if (supplicant_initialized) {
        check(esp_supplicant_deinit(), "ap_auth_deinit");
        supplicant_initialized = false;
    }
    if (driver_initialized) {
        check(esp_wifi_deinit_internal(), "ap_driver_deinit");
        driver_initialized = false;
    }
}

bool softap_driver_start(const uint8_t password[64])
{
    wifi_radio_init();
    wifi_init_config_t driver = WIFI_INIT_CONFIG_DEFAULT();
    driver.nvs_enable = 0;
    if (!check(esp_wifi_init_internal(&driver), "ap_driver_init")) {
        return false;
    }
    driver_initialized = true;
    if (!check(esp_supplicant_init(), "ap_auth_init")) {
        goto fail;
    }
    supplicant_initialized = true;

    const wifi_country_t country = {
        .cc = "01", .schan = 1, .nchan = 11, .max_tx_power = 20,
        .policy = WIFI_COUNTRY_POLICY_MANUAL,
    };
    if (!check(esp_wifi_set_storage(WIFI_STORAGE_RAM), "ap_storage") ||
        !check(esp_wifi_set_mode(WIFI_MODE_AP), "ap_mode") ||
        !check(esp_wifi_set_country(&country), "ap_country") ||
        !check(esp_wifi_set_protocol(WIFI_IF_AP, WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G |
                                     WIFI_PROTOCOL_11N), "ap_protocol") ||
        !check(esp_wifi_set_bandwidth(WIFI_IF_AP, WIFI_BW20), "ap_bandwidth")) {
        goto fail;
    }

    wifi_config_t config = {
        .ap = {
            .ssid = SOFTAP_SSID,
            .ssid_len = sizeof(SOFTAP_SSID) - 1,
            .channel = SOFTAP_CHANNEL,
            .authmode = WIFI_AUTH_WPA2_PSK,
            .max_connection = 1,
            .beacon_interval = 100,
            .pairwise_cipher = WIFI_CIPHER_TYPE_CCMP,
            .pmf_cfg = { .capable = true, .required = false },
        },
    };
    memcpy(config.ap.password, password, sizeof(config.ap.password));
    esp_err_t result = esp_wifi_set_config(WIFI_IF_AP, &config);
    wipe_password(config.ap.password);
    if (!check(result, "ap_config") || !check(esp_wifi_start(), "ap_start")) {
        goto fail;
    }
    driver_started = true;
    return true;

fail:
    softap_driver_stop();
    return false;
}
