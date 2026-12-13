#ifndef GAGENTS_PROVISION_WIRE_H
#define GAGENTS_PROVISION_WIRE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define PROV_WIRE_VERSION_JSON \
    "{\"prov\":{\"ver\":\"netprov-v1.2\",\"sec_ver\":2,\"sec_patch_ver\":1,\"cap\":[\"wifi_prov\"]}}"

enum {
    PROV_WIRE_FRAME_MAX = 512,
    PROV_WIRE_PUBLIC_KEY_MAX = 384,
    PROV_WIRE_PROOF_LEN = 64,
    PROV_WIRE_SALT_LEN = 16,
    PROV_WIRE_NONCE_LEN = 12,
};

enum prov_wire_status {
    PROV_WIRE_SUCCESS = 0,
    PROV_WIRE_INVALID_SEC_SCHEME = 1,
    PROV_WIRE_INVALID_PROTO = 2,
    PROV_WIRE_TOO_MANY_SESSIONS = 3,
    PROV_WIRE_INVALID_ARGUMENT = 4,
    PROV_WIRE_INTERNAL_ERROR = 5,
    PROV_WIRE_CRYPTO_ERROR = 6,
    PROV_WIRE_INVALID_SESSION = 7,
};

struct prov_wire_span {
    const uint8_t *data;
    size_t len;
};

enum prov_wire_session_command {
    PROV_WIRE_SESSION_HELLO = 0,
    PROV_WIRE_SESSION_PROOF = 2,
};

struct prov_wire_session {
    enum prov_wire_session_command command;
    struct prov_wire_span username;
    struct prov_wire_span client_value;
};

enum prov_wire_config_command {
    PROV_WIRE_GET_STATUS = 0,
    PROV_WIRE_SET_CONFIG = 2,
    PROV_WIRE_APPLY_CONFIG = 4,
};

struct prov_wire_config {
    enum prov_wire_config_command command;
    struct prov_wire_span ssid;
    struct prov_wire_span passphrase;
};

enum prov_wire_wifi_state {
    PROV_WIRE_CONNECTED = 0,
    PROV_WIRE_CONNECTING = 1,
    PROV_WIRE_DISCONNECTED = 2,
    PROV_WIRE_CONNECTION_FAILED = 3,
};

enum prov_wire_wifi_failure {
    PROV_WIRE_AUTH_ERROR = 0,
    PROV_WIRE_NETWORK_NOT_FOUND = 1,
};

// Decoders borrow data from the caller's frame and leave their output alone on
// failure. The caller validates Wi-Fi credential lengths and clears the frame.
bool prov_wire_parse_session(const uint8_t *data, size_t len, struct prov_wire_session *session);
bool prov_wire_parse_config(const uint8_t *data, size_t len, struct prov_wire_config *config);
bool prov_wire_parse_wifi_reset(const uint8_t *data, size_t len);

// Encoders return the byte count, or zero on error. Session output must not
// overlap the public key and salt (hello), or proof and nonce (proof).
size_t prov_wire_encode_session(uint8_t *out, size_t cap, enum prov_wire_session_command command,
                               enum prov_wire_status status, struct prov_wire_span device_value,
                               struct prov_wire_span salt_or_nonce);
size_t prov_wire_encode_config_ack(uint8_t *out, size_t cap, enum prov_wire_config_command command,
                                  enum prov_wire_status status);
size_t prov_wire_encode_wifi_reset(uint8_t *out, size_t cap, enum prov_wire_status status);

// ipv4 is required only for CONNECTED and is given in network byte order.
// failure is encoded only for CONNECTION_FAILED.
size_t prov_wire_encode_wifi_status(uint8_t *out, size_t cap, enum prov_wire_wifi_state state,
                                   enum prov_wire_wifi_failure failure, const uint8_t ipv4[4]);

#endif
