#include "server.h"
#include "../security.h"
#include "wifi_os.h"

static struct prov_state state;
static struct prov_protocol protocol;
static uint32_t now;
static unsigned crypto_yields;

void *kernel_current_task(void)
{
    return &crypto_yields;
}

void kernel_sleep_ms(uint32_t ms)
{
    (void)ms;
    ++crypto_yields;
}

unsigned host_crypto_yields(void)
{
    return crypto_yields;
}

/* Stand-in for the C3 RNG and station callbacks in this host test only. */
int wifi_random_bytes(uint8_t *bytes, size_t length)
{
    static uint8_t next = 17;
    for (size_t index = 0; index < length; ++index) {
        bytes[index] = next++;
    }
    return 0;
}

static bool station_start(const struct prov_credentials *credentials)
{
    return credentials->ssid_len != 0 && credentials->passphrase[0] != 0;
}

static void station_clear(void)
{
    prov_state_station_cleared(&state);
}

void host_init(void)
{
    static const struct prov_station_ops station = {station_start, station_clear};
    prov_security_close();
    prov_state_init(&state, &station);
    prov_protocol_init(&protocol, &state);
    now = 0;
    crypto_yields = 0;
}

size_t host_exchange(enum prov_endpoint endpoint, const uint8_t *request, size_t length,
                     uint8_t response[PROV_WIRE_FRAME_MAX])
{
    return prov_protocol_exchange(&protocol, 1, ++now, endpoint, request, length, response);
}

void host_station_failed(enum prov_failure reason)
{
    now += 1000;
    prov_state_poll(&state, now);
    prov_state_station_failed(&state, reason);
}

void host_dhcp_timeout(void)
{
    now += 1000;
    prov_state_poll(&state, now);
    prov_state_associated(&state, ++now);
    now += 15000;
    prov_state_poll(&state, now);
}

void host_got_ipv4(void)
{
    static const uint8_t address[] = {192, 0, 2, 77};
    now += 1000;
    prov_state_poll(&state, now);
    prov_state_associated(&state, ++now);
    prov_state_got_ipv4(&state, address);
}
