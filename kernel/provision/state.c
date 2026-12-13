#include "state.h"

#include <string.h>

enum { APPLY_REPLY_MS = 1000, ASSOCIATION_TIMEOUT_MS = 20000, DHCP_TIMEOUT_MS = 15000 };

void prov_zero(void *buffer, size_t length)
{
    volatile uint8_t *bytes = buffer;
    while (length--) {
        *bytes++ = 0;
    }
}

void prov_state_init(struct prov_state *state, const struct prov_station_ops *station)
{
    prov_zero(state, sizeof(*state));
    state->station = station;
    state->phase = PROV_WAITING;
}

bool prov_state_set(struct prov_state *state, const uint8_t *ssid, size_t ssid_len,
                    const uint8_t *passphrase, size_t passphrase_len)
{
    if (state->phase != PROV_WAITING && state->phase != PROV_STAGED &&
        state->phase != PROV_FAILED) {
        return false;
    }
    if (state->phase == PROV_STAGED) {
        prov_state_session_closed(state);
    }
    if (!ssid || !ssid_len || ssid_len > PROV_SSID_MAX || memchr(ssid, 0, ssid_len) ||
        !passphrase || passphrase_len < 8 || passphrase_len > PROV_PASSPHRASE_MAX) {
        return false;
    }
    for (size_t i = 0; i < passphrase_len; ++i) {
        if (passphrase[i] < 0x20 || passphrase[i] > 0x7e) {
            return false;
        }
    }

    prov_zero(&state->credentials, sizeof(state->credentials));
    memcpy(state->credentials.ssid, ssid, ssid_len);
    memcpy(state->credentials.passphrase, passphrase, passphrase_len);
    state->credentials.ssid_len = ssid_len;
    state->phase = PROV_STAGED;
    state->failure = PROV_FAILURE_NONE;
    return true;
}

bool prov_state_apply(struct prov_state *state, uint32_t now_ms)
{
    if (state->phase != PROV_STAGED) {
        return false;
    }
    state->phase = PROV_QUEUED;
    // Give the selected transport time to send the acknowledgment before scanning.
    state->expires_at = now_ms + APPLY_REPLY_MS;
    return true;
}

bool prov_state_reset_failed(struct prov_state *state)
{
    if (state->phase == PROV_FAILED) {
        state->failure = PROV_FAILURE_NONE;
        state->phase = PROV_WAITING;
    }
    return state->phase == PROV_WAITING;
}

void prov_state_session_closed(struct prov_state *state)
{
    if (state->phase == PROV_STAGED || state->phase == PROV_QUEUED) {
        prov_zero(&state->credentials, sizeof(state->credentials));
        state->phase = PROV_WAITING;
    }
}

void prov_state_poll(struct prov_state *state, uint32_t now_ms)
{
    if ((int32_t)(now_ms - state->expires_at) < 0) {
        return;
    }
    if (state->phase == PROV_QUEUED) {
        state->phase = PROV_ASSOCIATING;
        state->expires_at = now_ms + ASSOCIATION_TIMEOUT_MS;
        bool started = state->station->start(&state->credentials);
        prov_zero(&state->credentials, sizeof(state->credentials));
        if (!started) {
            prov_state_station_failed(state, PROV_FAILURE_DRIVER);
        }
    } else if (state->phase == PROV_ASSOCIATING) {
        prov_state_station_failed(state, PROV_FAILURE_ASSOCIATION_TIMEOUT);
    } else if (state->phase == PROV_DHCP) {
        prov_state_station_failed(state, PROV_FAILURE_DHCP_TIMEOUT);
    }
}

void prov_state_associated(struct prov_state *state, uint32_t now_ms)
{
    if (state->phase == PROV_ASSOCIATING) {
        state->phase = PROV_DHCP;
        state->expires_at = now_ms + DHCP_TIMEOUT_MS;
    }
}

void prov_state_got_ipv4(struct prov_state *state, const uint8_t ipv4[4])
{
    if (state->phase == PROV_DHCP && (ipv4[0] || ipv4[1] || ipv4[2] || ipv4[3])) {
        memcpy(state->ipv4, ipv4, sizeof(state->ipv4));
        state->phase = PROV_CONNECTED;
    }
}

void prov_state_station_failed(struct prov_state *state, enum prov_failure failure)
{
    if (state->phase == PROV_ASSOCIATING || state->phase == PROV_DHCP ||
        state->phase == PROV_CONNECTED) {
        state->failure = failure;
        state->phase = PROV_RECOVERING;
        prov_zero(state->ipv4, sizeof(state->ipv4));
        state->station->clear();
    }
}

void prov_state_station_cleared(struct prov_state *state)
{
    if (state->phase == PROV_RECOVERING) {
        state->phase = PROV_FAILED;
    }
}
