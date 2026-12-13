#include "esp_wifi.h"

#include "runtime.h"
#include "wifi_os.h"

#include <stdarg.h>
#include <string.h>

_Static_assert(sizeof(wifi_regdomain_t) == 3, "C3 domain ABI");
_Static_assert(sizeof(wifi_regulatory_t) == 10, "C3 regulatory ABI");

// Fixed world profile, with an application country policy of channels 1–11.
const wifi_regdomain_t regdomain_table[WIFI_MAX_SUPPORT_COUNTRY_NUM] = {
    { .cn = { '0', '1' }, .regulatory_type = 0 },
};
const wifi_regulatory_t regulatory_data[] = {
    { .n_reg_rules = 1, .reg_rules = {
        { .start_channel = 1, .end_channel = 11, .max_bandwidth = 2, .max_eirp = 20 },
    }},
};

// Fixed archive references from inactive optional features. ESP-NOW is not
// registered, and the Mesh timer call is gated by the driver's Mesh state.
uint8_t g_espnow_user_oui[3] = { 0x18, 0xfe, 0x34 };

int mesh_sta_auth_expire_time(void)
{
    return 1200;
}

int puts(const char *text)
{
    return ets_printf("%s\r\n", text);
}

int net80211_printf(const char *format, ...)
{
    (void)format;
    return 0;
}

int pp_printf(const char *format, ...)
{
    (void)format;
    return 0;
}

// wifi_set_default_ssid is the sole sprintf caller in the pinned link.
int __wrap_sprintf(char *buffer, const char *format, ...)
{
    const char digits[] = "0123456789ABCDEF";
    if (strcmp(format, "ESP_%02X%02X%02X")) {
        wifi_fatal("driver_format", 0);
    }
    memcpy(buffer, "ESP_", 4);
    va_list args;
    va_start(args, format);
    for (unsigned i = 0; i < 3; ++i) {
        unsigned byte = (unsigned)va_arg(args, int) & 255;
        buffer[4 + i * 2] = digits[byte >> 4];
        buffer[5 + i * 2] = digits[byte & 15];
    }
    va_end(args);
    buffer[10] = '\0';
    return 10;
}
