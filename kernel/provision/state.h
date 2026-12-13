#ifndef GAGENTS_PROVISION_STATE_H
#define GAGENTS_PROVISION_STATE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { PROV_SSID_MAX = 32, PROV_PASSPHRASE_MAX = 63 };

enum prov_phase {
    PROV_WAITING,
    PROV_STAGED,
    PROV_QUEUED,
    PROV_ASSOCIATING,
    PROV_DHCP,
    PROV_CONNECTED,
    PROV_RECOVERING,
    PROV_FAILED,
};

enum prov_failure {
    PROV_FAILURE_NONE,
    PROV_FAILURE_AUTH,
    PROV_FAILURE_NO_AP,
    PROV_FAILURE_ASSOCIATION_TIMEOUT,
    PROV_FAILURE_DHCP_TIMEOUT,
    PROV_FAILURE_DRIVER,
    PROV_FAILURE_LINK_LOST,
};

struct prov_credentials {
    uint8_t ssid[PROV_SSID_MAX];
    uint8_t passphrase[PROV_PASSPHRASE_MAX + 1];
    size_t ssid_len;
};

struct prov_station_ops {
    /* start consumes the credentials synchronously and reports link events later. */
    bool (*start)(const struct prov_credentials *credentials);
    /* clear starts teardown, including clearing the driver's RAM credentials. */
    void (*clear)(void);
};

/* Run all transitions in the same task as the station network stack. */
struct prov_state {
    const struct prov_station_ops *station;
    enum prov_phase phase;
    enum prov_failure failure;
    uint32_t expires_at;
    uint8_t ipv4[4];
    struct prov_credentials credentials;
};

void prov_zero(void *buffer, size_t length);
void prov_state_init(struct prov_state *state, const struct prov_station_ops *station);
bool prov_state_set(struct prov_state *state, const uint8_t *ssid, size_t ssid_len,
                    const uint8_t *passphrase, size_t passphrase_len);
bool prov_state_apply(struct prov_state *state, uint32_t now_ms);
bool prov_state_reset_failed(struct prov_state *state);
void prov_state_session_closed(struct prov_state *state);
void prov_state_poll(struct prov_state *state, uint32_t now_ms);
void prov_state_associated(struct prov_state *state, uint32_t now_ms);
void prov_state_got_ipv4(struct prov_state *state, const uint8_t ipv4[4]);
void prov_state_station_failed(struct prov_state *state, enum prov_failure failure);
void prov_state_station_cleared(struct prov_state *state);

#endif
