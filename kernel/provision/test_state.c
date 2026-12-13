#include "state.h"

#include <assert.h>
#include <string.h>

static const uint8_t ssid[] = "test-network";
static const uint8_t password[] = "test-password";
static const uint8_t ipv4[] = {192, 0, 2, 1};
static unsigned starts, clears;
static bool start_ok = true;

static bool station_start(const struct prov_credentials *credentials)
{
    assert(credentials->ssid_len == sizeof(ssid) - 1);
    assert(!memcmp(credentials->ssid, ssid, credentials->ssid_len));
    assert(!memcmp(credentials->passphrase, password, sizeof(password)));
    ++starts;
    return start_ok;
}

static void station_clear(void)
{
    ++clears;
}

static void assert_credentials_cleared(const struct prov_state *state)
{
    const uint8_t *bytes = (const uint8_t *)&state->credentials;
    for (size_t i = 0; i < sizeof(state->credentials); ++i) {
        assert(bytes[i] == 0);
    }
}

static bool set_credentials(struct prov_state *state)
{
    return prov_state_set(state, ssid, sizeof(ssid) - 1, password, sizeof(password) - 1);
}

static void start_attempt(struct prov_state *state, uint32_t now)
{
    unsigned before = starts;
    assert(set_credentials(state));
    assert(prov_state_apply(state, now - 1000));
    assert(!prov_state_apply(state, now - 1000));
    prov_state_poll(state, now - 1);
    assert(starts == before);
    prov_state_poll(state, now);
    assert(starts == before + 1);
    assert_credentials_cleared(state);
}

int main(void)
{
    const struct prov_station_ops station = {station_start, station_clear};
    struct prov_state state;
    prov_state_init(&state, &station);

    assert(!prov_state_apply(&state, 0));
    assert(!prov_state_set(&state, ssid, sizeof(ssid) - 1, password, 7));
    assert(!prov_state_set(&state, ssid, sizeof(ssid), password, sizeof(password) - 1));
    assert(set_credentials(&state));
    assert(!prov_state_set(&state, ssid, sizeof(ssid) - 1, password, 7));
    assert(!prov_state_apply(&state, 0));
    assert_credentials_cleared(&state);
    assert(set_credentials(&state));
    prov_state_session_closed(&state);
    assert_credentials_cleared(&state);
    assert(state.phase == PROV_WAITING);

    start_attempt(&state, 100);
    assert(state.phase == PROV_ASSOCIATING);
    prov_state_station_failed(&state, PROV_FAILURE_AUTH);
    assert(state.phase == PROV_RECOVERING && clears == 1);
    assert(!set_credentials(&state));
    assert(!prov_state_reset_failed(&state));
    prov_state_got_ipv4(&state, ipv4);
    prov_state_station_cleared(&state);
    assert(state.phase == PROV_FAILED && state.failure == PROV_FAILURE_AUTH);
    assert(prov_state_reset_failed(&state));
    assert(state.phase == PROV_WAITING && state.failure == PROV_FAILURE_NONE);

    start_attempt(&state, 200);
    prov_state_associated(&state, 400);
    assert(state.phase == PROV_DHCP);
    prov_state_poll(&state, state.expires_at);
    assert(state.phase == PROV_RECOVERING && clears == 2);
    assert(state.failure == PROV_FAILURE_DHCP_TIMEOUT);
    prov_state_station_cleared(&state);

    start_attempt(&state, UINT32_MAX - 100);
    prov_state_poll(&state, UINT32_MAX);
    prov_state_poll(&state, state.expires_at - 1);
    assert(state.phase == PROV_ASSOCIATING);
    prov_state_poll(&state, state.expires_at);
    assert(state.phase == PROV_RECOVERING && clears == 3);
    assert(state.failure == PROV_FAILURE_ASSOCIATION_TIMEOUT);
    prov_state_station_cleared(&state);

    start_attempt(&state, 50);
    prov_state_got_ipv4(&state, ipv4);
    assert(state.phase == PROV_ASSOCIATING);
    prov_state_associated(&state, 60);
    prov_state_got_ipv4(&state, (uint8_t[4]){0});
    assert(state.phase == PROV_DHCP);
    prov_state_got_ipv4(&state, ipv4);
    assert(state.phase == PROV_CONNECTED);
    assert(!memcmp(state.ipv4, ipv4, sizeof(ipv4)));
    prov_state_session_closed(&state);
    assert(state.phase == PROV_CONNECTED);
    prov_state_station_failed(&state, PROV_FAILURE_LINK_LOST);
    assert(!memcmp(state.ipv4, (uint8_t[4]){0}, sizeof(ipv4)));
    prov_state_station_cleared(&state);

    start_ok = false;
    start_attempt(&state, 80);
    assert(state.phase == PROV_RECOVERING && state.failure == PROV_FAILURE_DRIVER);

    prov_state_init(&state, &station);
    assert(state.phase == PROV_WAITING && state.failure == PROV_FAILURE_NONE);
    assert_credentials_cleared(&state);
    return 0;
}
