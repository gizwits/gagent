#ifndef GAGENTS_WIFI_WPA_PROFILE_H
#define GAGENTS_WIFI_WPA_PROFILE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

bool wifi_sha1_claim(void);
void wifi_sha1_release(void);
int wifi_sha1_vector(size_t count, const uint8_t *data[], const size_t *length,
                     uint8_t *digest);
int wifi_hw_pbkdf2_sha1(const char *password, const uint8_t *ssid, size_t ssid_len,
                        int iterations, uint8_t *key, size_t key_len);

void wifi_wpa_profile_begin_attempt(void);
void wifi_wpa_profile_report(void);

#endif
