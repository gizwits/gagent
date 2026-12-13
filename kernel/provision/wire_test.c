/* Host-side interop checks against fixtures encoded with protoc from the
 * ESP-IDF v6.0.1 and network_provisioning 1.4.0 schemas. */
#include "wire.h"

#include <assert.h>
#include <string.h>

static void test_session(void)
{
    static const uint8_t hello_header[] = {
        0x10, 0x02, 0x62, 0x90, 0x03, 0xa2, 0x01, 0x8c, 0x03,
        0x0a, 0x08, 'w', 'i', 'f', 'i', 'p', 'r', 'o', 'v', 0x12, 0xff, 0x02,
    };
    static const uint8_t proof_header[] = {
        0x10, 0x02, 0x62, 0x47, 0x08, 0x02, 0xb2, 0x01, 0x42, 0x0a, 0x40,
    };
    static const uint8_t hello_response_header[] = {
        0x10, 0x02, 0x62, 0x9b, 0x03, 0x08, 0x01, 0xaa, 0x01, 0x95, 0x03, 0x12, 0x80, 0x03,
    };
    uint8_t hello[405], proof[75];
    memcpy(hello, hello_header, sizeof(hello_header));
    memset(hello + sizeof(hello_header), 'A', sizeof(hello) - sizeof(hello_header));
    memcpy(proof, proof_header, sizeof(proof_header));
    memset(proof + sizeof(proof_header), 'M', PROV_WIRE_PROOF_LEN);

    struct prov_wire_session session;
    assert(prov_wire_parse_session(hello, sizeof(hello), &session));
    assert(session.command == PROV_WIRE_SESSION_HELLO);
    assert(session.username.data == hello + 11 && session.username.len == 8);
    assert(session.client_value.data == hello + sizeof(hello_header));
    assert(session.client_value.len == PROV_WIRE_PUBLIC_KEY_MAX - 1);
    for (size_t len = 0; len < sizeof(hello); ++len) {
        assert(!prov_wire_parse_session(hello, len, &session));
    }
    hello[1] = 1;
    assert(!prov_wire_parse_session(hello, sizeof(hello), &session));
    assert(prov_wire_parse_session(proof, sizeof(proof), &session));
    assert(session.command == PROV_WIRE_SESSION_PROOF && session.username.len == 0);
    assert(session.client_value.data == proof + sizeof(proof_header));
    assert(session.client_value.len == PROV_WIRE_PROOF_LEN);

    uint8_t out[PROV_WIRE_FRAME_MAX];
    uint8_t public_key[PROV_WIRE_PUBLIC_KEY_MAX], salt[PROV_WIRE_SALT_LEN];
    memset(public_key, 'B', sizeof(public_key));
    memset(salt, 'S', sizeof(salt));
    const struct prov_wire_span key_span = {public_key, sizeof(public_key)};
    const struct prov_wire_span salt_span = {salt, sizeof(salt)};
    assert(prov_wire_encode_session(out, 415, PROV_WIRE_SESSION_HELLO,
                                    PROV_WIRE_SUCCESS, key_span, salt_span) == 0);
    assert(prov_wire_encode_session(out, sizeof(out), PROV_WIRE_SESSION_HELLO,
                                    PROV_WIRE_SUCCESS, key_span, salt_span) == 416);
    assert(memcmp(out, hello_response_header, sizeof(hello_response_header)) == 0);
    assert(memcmp(out + sizeof(hello_response_header), public_key, sizeof(public_key)) == 0);
    assert(out[398] == 0x1a && out[399] == sizeof(salt));
    assert(memcmp(out + 400, salt, sizeof(salt)) == 0);
}

static void test_config(void)
{
    static const uint8_t set[] = {
        0x08, 0x02, 0x62, 0x15, 0x0a, 0x07, 'f', 'i', 'x', 't', 'u', 'r', 'e',
        0x12, 0x0a, 'p', 'a', 's', 's', 'p', 'h', 'r', 'a', 's', 'e',
    };
    static const uint8_t get_status[] = {0x52, 0x00};
    static const uint8_t apply[] = {0x08, 0x04, 0x72, 0x00};
    static const uint8_t mismatched[] = {0x08, 0x02, 0x52, 0x00};
    static const uint8_t duplicate[] = {0x52, 0x00, 0x52, 0x00};
    static const uint8_t overflow[] = {
        0x52, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x02,
    };
    struct prov_wire_config config;
    assert(prov_wire_parse_config(set, sizeof(set), &config));
    assert(config.command == PROV_WIRE_SET_CONFIG);
    assert(config.ssid.data == set + 6 && config.ssid.len == 7);
    assert(config.passphrase.data == set + 15 && config.passphrase.len == 10);
    for (size_t len = 0; len < sizeof(set); ++len) {
        assert(!prov_wire_parse_config(set, len, &config));
    }
    assert(prov_wire_parse_config(get_status, sizeof(get_status), &config));
    assert(config.command == PROV_WIRE_GET_STATUS);
    assert(prov_wire_parse_config(apply, sizeof(apply), &config));
    assert(config.command == PROV_WIRE_APPLY_CONFIG);
    assert(!prov_wire_parse_config(mismatched, sizeof(mismatched), &config));
    assert(!prov_wire_parse_config(duplicate, sizeof(duplicate), &config));
    assert(!prov_wire_parse_config(overflow, sizeof(overflow), &config));

    uint8_t out[32];
    const uint8_t set_ack[] = {0x08, 0x03, 0x6a, 0x00};
    const uint8_t apply_ack[] = {0x08, 0x05, 0x7a, 0x02, 0x08, 0x04};
    const uint8_t failed[] = {0x08, 0x01, 0x5a, 0x04, 0x10, 0x03, 0x50, 0x00};
    const uint8_t connected[] = {
        0x08, 0x01, 0x5a, 0x12, 0x5a, 0x10, 0x0a, 0x0e,
        '1', '9', '2', '.', '1', '6', '8', '.', '1', '9', '.', '1', '0', '0',
    };
    const uint8_t ipv4[] = {192, 168, 19, 100};
    assert(prov_wire_encode_config_ack(out, sizeof(out), PROV_WIRE_SET_CONFIG,
                                       PROV_WIRE_SUCCESS) == sizeof(set_ack));
    assert(memcmp(out, set_ack, sizeof(set_ack)) == 0);
    assert(prov_wire_encode_config_ack(out, sizeof(out), PROV_WIRE_APPLY_CONFIG,
                                       PROV_WIRE_INVALID_ARGUMENT) == sizeof(apply_ack));
    assert(memcmp(out, apply_ack, sizeof(apply_ack)) == 0);
    assert(prov_wire_encode_wifi_status(out, sizeof(out), PROV_WIRE_CONNECTION_FAILED,
                                        PROV_WIRE_AUTH_ERROR, NULL) == sizeof(failed));
    assert(memcmp(out, failed, sizeof(failed)) == 0);
    assert(prov_wire_encode_wifi_status(out, sizeof(out), PROV_WIRE_CONNECTED,
                                        PROV_WIRE_AUTH_ERROR, ipv4) == sizeof(connected));
    assert(memcmp(out, connected, sizeof(connected)) == 0);
}

static void test_reset(void)
{
    const uint8_t request[] = {0x08, 0x01, 0x5a, 0x00};
    const uint8_t response[] = {0x08, 0x02, 0x62, 0x00};
    const uint8_t error[] = {0x08, 0x02, 0x10, 0x05, 0x62, 0x00};
    uint8_t out[sizeof(error)];
    assert(prov_wire_parse_wifi_reset(request, sizeof(request)));
    assert(!prov_wire_parse_wifi_reset(response, sizeof(response)));
    assert(prov_wire_encode_wifi_reset(out, sizeof(out), PROV_WIRE_SUCCESS) == sizeof(response));
    assert(memcmp(out, response, sizeof(response)) == 0);
    assert(prov_wire_encode_wifi_reset(out, sizeof(out), PROV_WIRE_INTERNAL_ERROR) == sizeof(error));
    assert(memcmp(out, error, sizeof(error)) == 0);
}

int main(void)
{
    test_session();
    test_config();
    test_reset();
    return 0;
}
