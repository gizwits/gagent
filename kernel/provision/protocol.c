#include "protocol.h"
#include "security.h"

#include <string.h>

enum { PROOF_TIMEOUT_MS = 30000, SESSION_TIMEOUT_MS = 300000 };

void prov_protocol_init(struct prov_protocol *protocol, struct prov_state *state)
{
    *protocol = (struct prov_protocol){.state = state};
}

void prov_protocol_close(struct prov_protocol *protocol, uint32_t client)
{
    if (protocol->phase != PROV_SESSION_IDLE && protocol->client == client) {
        prov_security_close();
        prov_state_session_closed(protocol->state);
        protocol->client = 0;
        protocol->phase = PROV_SESSION_IDLE;
    }
}

void prov_protocol_poll(struct prov_protocol *protocol, uint32_t now_ms)
{
    uint32_t timeout = protocol->phase == PROV_SESSION_PROOF ? PROOF_TIMEOUT_MS : SESSION_TIMEOUT_MS;
    if (now_ms - protocol->last_activity >= timeout) {
        prov_protocol_close(protocol, protocol->client);
    }
}

static size_t exchange_session(struct prov_protocol *protocol, uint32_t client,
                               const uint8_t *request, size_t length, uint8_t *response)
{
    struct prov_wire_session message;
    if (!prov_wire_parse_session(request, length, &message)) {
        return 0;
    }
    if (message.command == PROV_WIRE_SESSION_HELLO) {
        if (protocol->phase != PROV_SESSION_IDLE && protocol->client != client) {
            return prov_wire_encode_session(response, PROV_WIRE_FRAME_MAX, message.command,
                                            PROV_WIRE_TOO_MANY_SESSIONS,
                                            (struct prov_wire_span){0}, (struct prov_wire_span){0});
        }
        prov_protocol_close(protocol, client);
        uint8_t key[PROV_WIRE_PUBLIC_KEY_MAX], salt[PROV_WIRE_SALT_LEN];
        size_t key_len = prov_security_hello(message.username, message.client_value, key, salt);
        bool ok = key_len && key_len <= sizeof(key);
        if (ok) {
            protocol->client = client;
            protocol->phase = PROV_SESSION_PROOF;
        } else {
            prov_security_close();
        }
        return prov_wire_encode_session(response, PROV_WIRE_FRAME_MAX, message.command,
                                        ok ? PROV_WIRE_SUCCESS : PROV_WIRE_CRYPTO_ERROR,
                                        (struct prov_wire_span){key, key_len},
                                        (struct prov_wire_span){salt, sizeof(salt)});
    }

    if (protocol->phase != PROV_SESSION_PROOF || protocol->client != client) {
        return prov_wire_encode_session(response, PROV_WIRE_FRAME_MAX, message.command,
                                        PROV_WIRE_INVALID_SESSION,
                                        (struct prov_wire_span){0}, (struct prov_wire_span){0});
    }
    uint8_t proof[PROV_WIRE_PROOF_LEN], nonce[PROV_WIRE_NONCE_LEN];
    bool ok = prov_security_proof(message.client_value.data, proof, nonce);
    if (ok) {
        protocol->phase = PROV_SESSION_READY;
    } else {
        prov_protocol_close(protocol, client);
    }
    return prov_wire_encode_session(response, PROV_WIRE_FRAME_MAX, message.command,
                                    ok ? PROV_WIRE_SUCCESS : PROV_WIRE_CRYPTO_ERROR,
                                    (struct prov_wire_span){proof, sizeof(proof)},
                                    (struct prov_wire_span){nonce, sizeof(nonce)});
}

static size_t wifi_status(const struct prov_state *state, uint8_t *response, size_t capacity)
{
    enum prov_wire_wifi_state status = PROV_WIRE_DISCONNECTED;
    enum prov_wire_wifi_failure failure = PROV_WIRE_AUTH_ERROR;
    switch (state->phase) {
    case PROV_QUEUED:
    case PROV_ASSOCIATING:
    case PROV_DHCP:
    case PROV_RECOVERING:
        status = PROV_WIRE_CONNECTING;
        break;
    case PROV_CONNECTED:
        status = PROV_WIRE_CONNECTED;
        break;
    case PROV_FAILED:
        if (state->failure == PROV_FAILURE_AUTH || state->failure == PROV_FAILURE_NO_AP) {
            status = PROV_WIRE_CONNECTION_FAILED;
            failure = state->failure == PROV_FAILURE_NO_AP ? PROV_WIRE_NETWORK_NOT_FOUND : PROV_WIRE_AUTH_ERROR;
        }
        break;
    case PROV_WAITING:
    case PROV_STAGED:
        break;
    }
    return prov_wire_encode_wifi_status(response, capacity, status, failure, state->ipv4);
}

static size_t exchange_config(struct prov_state *state, uint32_t now_ms, const uint8_t *request, size_t length,
                              uint8_t *response, size_t capacity)
{
    struct prov_wire_config message;
    if (!prov_wire_parse_config(request, length, &message)) {
        return 0;
    }
    if (message.command == PROV_WIRE_GET_STATUS) {
        return wifi_status(state, response, capacity);
    }
    bool ok = message.command == PROV_WIRE_SET_CONFIG
                  ? prov_state_set(state, message.ssid.data, message.ssid.len,
                                   message.passphrase.data, message.passphrase.len)
                  : prov_state_apply(state, now_ms);
    return prov_wire_encode_config_ack(response, capacity, message.command,
                                       ok ? PROV_WIRE_SUCCESS : PROV_WIRE_INVALID_ARGUMENT);
}

static size_t exchange_protected(struct prov_protocol *protocol, uint32_t now_ms, enum prov_endpoint endpoint,
                                 const uint8_t *request, size_t length, uint8_t *response)
{
    uint8_t plaintext[PROV_WIRE_FRAME_MAX - PROV_SECURITY_TAG_LEN];
    uint8_t reply[64];
    size_t reply_len = 0;
    if (length > PROV_SECURITY_TAG_LEN && prov_security_decrypt(request, length, plaintext)) {
        size_t plaintext_len = length - PROV_SECURITY_TAG_LEN;
        if (endpoint == PROV_ENDPOINT_CONFIG) {
            reply_len = exchange_config(protocol->state, now_ms, plaintext, plaintext_len, reply, sizeof(reply));
        } else if (endpoint == PROV_ENDPOINT_CONTROL && prov_wire_parse_wifi_reset(plaintext, plaintext_len)) {
            bool ok = prov_state_reset_failed(protocol->state);
            reply_len = prov_wire_encode_wifi_reset(reply, sizeof(reply),
                                                   ok ? PROV_WIRE_SUCCESS : PROV_WIRE_INVALID_ARGUMENT);
        }
    }
    prov_zero(plaintext, sizeof(plaintext));
    bool encrypted = reply_len && prov_security_encrypt(reply, reply_len, response);
    prov_zero(reply, sizeof(reply));
    return encrypted ? reply_len + PROV_SECURITY_TAG_LEN : 0;
}

size_t prov_protocol_exchange(struct prov_protocol *protocol, uint32_t client, uint32_t now_ms,
                              enum prov_endpoint endpoint, const uint8_t *request, size_t length,
                              uint8_t response[PROV_WIRE_FRAME_MAX])
{
    static const char version[] = PROV_WIRE_VERSION_JSON;
    if (!client || length > PROV_WIRE_FRAME_MAX || (length && !request)) {
        return 0;
    }
    prov_protocol_poll(protocol, now_ms);
    if (endpoint == PROV_ENDPOINT_VERSION) {
        memcpy(response, version, sizeof(version) - 1);
        return sizeof(version) - 1;
    }
    size_t reply_len = 0;
    if (endpoint == PROV_ENDPOINT_SESSION) {
        reply_len = exchange_session(protocol, client, request, length, response);
    } else if (protocol->phase == PROV_SESSION_READY && protocol->client == client) {
        reply_len = exchange_protected(protocol, now_ms, endpoint, request, length, response);
        if (!reply_len) {
            prov_protocol_close(protocol, client);
        }
    }
    if (reply_len && protocol->client == client) {
        protocol->last_activity = now_ms;
    }
    return reply_len;
}
