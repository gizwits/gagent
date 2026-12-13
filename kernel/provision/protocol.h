#ifndef GAGENTS_PROVISION_PROTOCOL_H
#define GAGENTS_PROVISION_PROTOCOL_H

#include "state.h"
#include "wire.h"

enum prov_endpoint {
    PROV_ENDPOINT_VERSION,
    PROV_ENDPOINT_SESSION,
    PROV_ENDPOINT_CONFIG,
    PROV_ENDPOINT_CONTROL,
};

enum prov_session_phase { PROV_SESSION_IDLE, PROV_SESSION_PROOF, PROV_SESSION_READY };

struct prov_protocol {
    struct prov_state *state;
    enum prov_session_phase phase;
    uint32_t client;
    uint32_t last_activity;
};

void prov_protocol_init(struct prov_protocol *protocol, struct prov_state *state);
void prov_protocol_poll(struct prov_protocol *protocol, uint32_t now_ms);
void prov_protocol_close(struct prov_protocol *protocol, uint32_t client);

/* Both transports provide a nonzero client ID and a PROV_WIRE_FRAME_MAX response buffer. */
size_t prov_protocol_exchange(struct prov_protocol *protocol, uint32_t client, uint32_t now_ms,
                              enum prov_endpoint endpoint, const uint8_t *request, size_t length,
                              uint8_t response[PROV_WIRE_FRAME_MAX]);

#endif
