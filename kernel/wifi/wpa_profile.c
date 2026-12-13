#include "wifi_os.h"
#include "wpa_profile.h"
#include "runtime.h"

#ifdef GAGENTS_WIFI_WPA_PROFILE
#include "utils/common.h"
#include "common/eapol_common.h"
#include "common/wpa_common.h"

static struct {
    uint32_t pbkdf2_us;
    uint32_t m1_us;
    uint32_t eapol_us;
    unsigned calls;
    unsigned hardware_calls;
    bool started;
    bool completed;
} profile;
#endif

int __real_pbkdf2_sha1(const char *password, const uint8_t *ssid, size_t ssid_len,
                       int iterations, uint8_t *key, size_t key_len);

int __wrap_pbkdf2_sha1(const char *password, const uint8_t *ssid, size_t ssid_len,
                       int iterations, uint8_t *key, size_t key_len)
{
#ifdef GAGENTS_WIFI_WPA_PROFILE
    const uint32_t start = (uint32_t)wifi_time_us();
#endif
    int result = -1;
#ifdef GAGENTS_WIFI_HW_SHA
    if (wifi_sha1_claim()) {
        result = wifi_hw_pbkdf2_sha1(password, ssid, ssid_len, iterations, key, key_len);
        wifi_sha1_release();
#ifdef GAGENTS_WIFI_WPA_PROFILE
        if (result == 0) {
            ++profile.hardware_calls;
        }
#endif
    }
#endif
    if (result != 0) {
        result = __real_pbkdf2_sha1(password, ssid, ssid_len, iterations, key, key_len);
    }
#ifdef GAGENTS_WIFI_WPA_PROFILE
    profile.pbkdf2_us += (uint32_t)wifi_time_us() - start;
    ++profile.calls;
#endif
    return result;
}

#ifdef GAGENTS_WIFI_WPA_PROFILE
int __real_wpa_sm_rx_eapol(uint8_t *source, uint8_t *packet, uint32_t length);
bool __real_esp_wifi_auth_done_internal(void);

int __wrap_wpa_sm_rx_eapol(uint8_t *source, uint8_t *packet, uint32_t length)
{
    const unsigned m1_flags = WPA_KEY_INFO_KEY_TYPE | WPA_KEY_INFO_ACK;
    const unsigned mask = m1_flags | WPA_KEY_INFO_MIC;
    const bool first_m1 = !profile.started && length >= 7 && packet[1] == IEEE802_1X_TYPE_EAPOL_KEY &&
                          ((((unsigned)packet[5] << 8) | packet[6]) & mask) == m1_flags;
    if (first_m1) {
        profile.started = true;
        profile.m1_us = (uint32_t)wifi_time_us();
    }
    int result = __real_wpa_sm_rx_eapol(source, packet, length);
    if (first_m1 && result != 1) {
        profile.started = false;
    }
    return result;
}

bool __wrap_esp_wifi_auth_done_internal(void)
{
    if (profile.started && !profile.completed) {
        profile.eapol_us = (uint32_t)wifi_time_us() - profile.m1_us;
        profile.completed = true;
    }
    return __real_esp_wifi_auth_done_internal();
}

void wifi_wpa_profile_begin_attempt(void)
{
    profile.started = false;
    profile.completed = false;
}

void wifi_wpa_profile_report(void)
{
    if (profile.calls && profile.completed) {
        ets_printf("WIFI WPA_TIMING pbkdf2_us=%u eapol_us=%u calls=%u hw_calls=%u\r\n",
                   profile.pbkdf2_us, profile.eapol_us, profile.calls, profile.hardware_calls);
    }
}
#endif
