#include "wire.h"

// Field numbers are from ESP-IDF v6.0.1 protocomm and the ESP Component
// Registry network_provisioning 1.4.0 protobuf schemas.
enum {
    PROTO_VARINT = 0,
    PROTO_FIXED64 = 1,
    PROTO_BYTES = 2,
    PROTO_FIXED32 = 5,
    SESSION_VERSION_FIELD = 2,
    SESSION_SEC2_FIELD = 12,
    SESSION_SEC2_VERSION = 2,
    SESSION_PAYLOAD_FIRST = 20,
    SESSION_PAYLOAD_LAST = 23,
    CONFIG_PAYLOAD_FIRST = 10,
    CONFIG_PAYLOAD_LAST = 21,
    CTRL_CMD_WIFI_RESET = 1,
    CTRL_RESP_WIFI_RESET = 2,
    CTRL_PAYLOAD_FIRST = 11,
    CTRL_PAYLOAD_LAST = 18,
};

struct proto_field {
    unsigned number;
    unsigned type;
    uint64_t value;
    struct prov_wire_span bytes;
};

static bool read_varint(struct prov_wire_span *input, uint64_t *value)
{
    *value = 0;
    for (unsigned shift = 0; shift <= 63 && input->len; shift += 7) {
        const uint8_t octet = *input->data++;
        --input->len;
        if (shift == 63 && octet > 1) {
            return false;
        }
        *value |= (uint64_t)(octet & 0x7f) << shift;
        if (octet < 0x80) {
            return true;
        }
    }
    return false;
}

static bool read_field(struct prov_wire_span *input, struct proto_field *field)
{
    uint64_t tag;
    if (!read_varint(input, &tag) || tag < 8 || tag > UINT32_MAX) {
        return false;
    }
    field->number = (unsigned)(tag >> 3);
    field->type = (unsigned)(tag & 7u);

    uint64_t len;
    switch (field->type) {
    case PROTO_VARINT:
        return read_varint(input, &field->value);
    case PROTO_BYTES:
        if (!read_varint(input, &len)) {
            return false;
        }
        break;
    case PROTO_FIXED64:
        len = 8;
        break;
    case PROTO_FIXED32:
        len = 4;
        break;
    default:
        return false;
    }
    if (len > input->len) {
        return false;
    }
    field->bytes = (struct prov_wire_span){input->data, (size_t)len};
    input->data += (size_t)len;
    input->len -= (size_t)len;
    return true;
}

static bool read_envelope(struct prov_wire_span input, unsigned type_field, unsigned payload_first,
                          unsigned payload_last, uint32_t *type, struct proto_field *payload)
{
    bool type_seen = false;
    *type = 0;
    payload->number = 0;
    while (input.len) {
        struct proto_field field;
        if (!read_field(&input, &field)) {
            return false;
        }
        if (field.number == type_field) {
            if (type_seen || field.type != PROTO_VARINT || field.value > UINT32_MAX) {
                return false;
            }
            type_seen = true;
            *type = (uint32_t)field.value;
        } else if (field.number >= payload_first && field.number <= payload_last) {
            if (payload->number || field.type != PROTO_BYTES) {
                return false;
            }
            payload->number = field.number;
            payload->bytes = field.bytes;
        }
    }
    return payload->number != 0;
}

static bool read_byte_fields(struct prov_wire_span input, struct prov_wire_span *fields,
                             unsigned field_count)
{
    while (input.len) {
        struct proto_field field;
        if (!read_field(&input, &field)) {
            return false;
        }
        if (field.number <= field_count) {
            struct prov_wire_span *span = &fields[field.number - 1];
            if (span->data || field.type != PROTO_BYTES) {
                return false;
            }
            *span = field.bytes;
        }
    }
    return true;
}

bool prov_wire_parse_session(const uint8_t *data, size_t len, struct prov_wire_session *session)
{
    if (!data || len > PROV_WIRE_FRAME_MAX || !session) {
        return false;
    }
    uint32_t version, command;
    struct proto_field security, payload;
    if (!read_envelope((struct prov_wire_span){data, len}, SESSION_VERSION_FIELD,
                       10, SESSION_SEC2_FIELD, &version, &security) ||
        version != SESSION_SEC2_VERSION || security.number != SESSION_SEC2_FIELD ||
        !read_envelope(security.bytes, 1, SESSION_PAYLOAD_FIRST, SESSION_PAYLOAD_LAST,
                       &command, &payload)) {
        return false;
    }

    struct prov_wire_span fields[2] = {0};
    switch (command) {
    case PROV_WIRE_SESSION_HELLO:
        // The SDK serializes the SRP public key without leading zeroes.
        if (payload.number != SESSION_PAYLOAD_FIRST ||
            !read_byte_fields(payload.bytes, fields, 2) || !fields[0].len ||
            !fields[1].len || fields[1].len > PROV_WIRE_PUBLIC_KEY_MAX) {
            return false;
        }
        *session = (struct prov_wire_session){PROV_WIRE_SESSION_HELLO, fields[0], fields[1]};
        return true;
    case PROV_WIRE_SESSION_PROOF:
        if (payload.number != SESSION_PAYLOAD_FIRST + PROV_WIRE_SESSION_PROOF ||
            !read_byte_fields(payload.bytes, fields, 1) || fields[0].len != PROV_WIRE_PROOF_LEN) {
            return false;
        }
        *session = (struct prov_wire_session){.command = PROV_WIRE_SESSION_PROOF,
                                              .client_value = fields[0]};
        return true;
    default:
        return false;
    }
}

bool prov_wire_parse_config(const uint8_t *data, size_t len, struct prov_wire_config *config)
{
    if (!data || len > PROV_WIRE_FRAME_MAX || !config) {
        return false;
    }
    uint32_t command;
    struct proto_field payload;
    if (!read_envelope((struct prov_wire_span){data, len}, 1, CONFIG_PAYLOAD_FIRST,
                       CONFIG_PAYLOAD_LAST, &command, &payload) ||
        (command != PROV_WIRE_GET_STATUS && command != PROV_WIRE_SET_CONFIG &&
         command != PROV_WIRE_APPLY_CONFIG) ||
        payload.number != CONFIG_PAYLOAD_FIRST + command) {
        return false;
    }

    // Like the official manager, this first release uses SSID and passphrase.
    struct prov_wire_span fields[2] = {0};
    if (!read_byte_fields(payload.bytes, fields, command == PROV_WIRE_SET_CONFIG ? 2 : 0)) {
        return false;
    }
    *config = (struct prov_wire_config){(enum prov_wire_config_command)command, fields[0], fields[1]};
    return true;
}

bool prov_wire_parse_wifi_reset(const uint8_t *data, size_t len)
{
    uint32_t command;
    struct proto_field payload;
    return data && len <= PROV_WIRE_FRAME_MAX &&
           read_envelope((struct prov_wire_span){data, len}, 1, CTRL_PAYLOAD_FIRST,
                         CTRL_PAYLOAD_LAST, &command, &payload) &&
           command == CTRL_CMD_WIFI_RESET && payload.number == CTRL_PAYLOAD_FIRST &&
           read_byte_fields(payload.bytes, NULL, 0);
}

static unsigned tag(unsigned field, unsigned type)
{
    return (field << 3) | type;
}

static size_t varint_len(size_t value)
{
    size_t len = 1;
    while (value >= 0x80) {
        value >>= 7;
        ++len;
    }
    return len;
}

static size_t bytes_len(unsigned field, size_t len)
{
    return varint_len(tag(field, PROTO_BYTES)) + varint_len(len) + len;
}

static void put_varint(uint8_t **out, size_t value)
{
    while (value >= 0x80) {
        *(*out)++ = (uint8_t)((value & 0x7f) | 0x80);
        value >>= 7;
    }
    *(*out)++ = (uint8_t)value;
}

static void put_enum(uint8_t **out, unsigned field, unsigned value)
{
    put_varint(out, tag(field, PROTO_VARINT));
    put_varint(out, value);
}

static void put_bytes_header(uint8_t **out, unsigned field, size_t len)
{
    put_varint(out, tag(field, PROTO_BYTES));
    put_varint(out, len);
}

static void put_bytes(uint8_t **out, unsigned field, struct prov_wire_span bytes)
{
    put_bytes_header(out, field, bytes.len);
    for (size_t i = 0; i < bytes.len; ++i) {
        *(*out)++ = bytes.data[i];
    }
}

size_t prov_wire_encode_session(uint8_t *out, size_t cap, enum prov_wire_session_command command,
                               enum prov_wire_status status, struct prov_wire_span device_value,
                               struct prov_wire_span salt_or_nonce)
{
    if ((command != PROV_WIRE_SESSION_HELLO && command != PROV_WIRE_SESSION_PROOF) ||
        (unsigned)status > PROV_WIRE_INVALID_SESSION) {
        return 0;
    }
    const bool hello = command == PROV_WIRE_SESSION_HELLO;
    const bool value_len_valid = hello
                                     ? device_value.len && device_value.len <= PROV_WIRE_PUBLIC_KEY_MAX
                                     : device_value.len == PROV_WIRE_PROOF_LEN;
    if (status == PROV_WIRE_SUCCESS &&
        (!device_value.data || !value_len_valid ||
         !salt_or_nonce.data || salt_or_nonce.len != (hello ? PROV_WIRE_SALT_LEN : PROV_WIRE_NONCE_LEN))) {
        return 0;
    }

    const unsigned response = (unsigned)command + 1;
    const unsigned field = SESSION_PAYLOAD_FIRST + response;
    const size_t response_len = status == PROV_WIRE_SUCCESS
                                    ? bytes_len(2, device_value.len) + bytes_len(3, salt_or_nonce.len)
                                    : 2;
    const size_t security_len = 2 + bytes_len(field, response_len);
    const size_t len = 2 + bytes_len(SESSION_SEC2_FIELD, security_len);
    if (!out || len > cap) {
        return 0;
    }
    put_enum(&out, SESSION_VERSION_FIELD, SESSION_SEC2_VERSION);
    put_bytes_header(&out, SESSION_SEC2_FIELD, security_len);
    put_enum(&out, 1, response);
    put_bytes_header(&out, field, response_len);
    if (status == PROV_WIRE_SUCCESS) {
        put_bytes(&out, 2, device_value);
        put_bytes(&out, 3, salt_or_nonce);
    } else {
        put_enum(&out, 1, (unsigned)status);
    }
    return len;
}

size_t prov_wire_encode_config_ack(uint8_t *out, size_t cap, enum prov_wire_config_command command,
                                  enum prov_wire_status status)
{
    if ((command != PROV_WIRE_SET_CONFIG && command != PROV_WIRE_APPLY_CONFIG) ||
        (unsigned)status > PROV_WIRE_INVALID_SESSION) {
        return 0;
    }
    const unsigned response = (unsigned)command + 1;
    const unsigned field = CONFIG_PAYLOAD_FIRST + response;
    const size_t response_len = status == PROV_WIRE_SUCCESS ? 0 : 2;
    const size_t len = 2 + bytes_len(field, response_len);
    if (!out || len > cap) {
        return 0;
    }
    put_enum(&out, 1, response);
    put_bytes_header(&out, field, response_len);
    if (status != PROV_WIRE_SUCCESS) {
        put_enum(&out, 1, (unsigned)status);
    }
    return len;
}

size_t prov_wire_encode_wifi_reset(uint8_t *out, size_t cap, enum prov_wire_status status)
{
    const size_t len = status == PROV_WIRE_SUCCESS ? 4 : 6;
    if (!out || len > cap || (unsigned)status > PROV_WIRE_INVALID_SESSION) {
        return 0;
    }
    put_enum(&out, 1, CTRL_RESP_WIFI_RESET);
    if (status != PROV_WIRE_SUCCESS) {
        put_enum(&out, 2, (unsigned)status);
    }
    put_bytes_header(&out, CTRL_PAYLOAD_FIRST + 1, 0);
    return len;
}

static size_t format_ipv4(uint8_t text[15], const uint8_t ipv4[4])
{
    size_t len = 0;
    for (size_t i = 0; i < 4; ++i) {
        const unsigned octet = ipv4[i];
        if (i) {
            text[len++] = '.';
        }
        if (octet >= 100) {
            text[len++] = (uint8_t)('0' + octet / 100);
        }
        if (octet >= 10) {
            text[len++] = (uint8_t)('0' + (octet / 10) % 10);
        }
        text[len++] = (uint8_t)('0' + octet % 10);
    }
    return len;
}

size_t prov_wire_encode_wifi_status(uint8_t *out, size_t cap, enum prov_wire_wifi_state state,
                                   enum prov_wire_wifi_failure failure, const uint8_t ipv4[4])
{
    if ((unsigned)state > PROV_WIRE_CONNECTION_FAILED ||
        (state == PROV_WIRE_CONNECTED && !ipv4) ||
        (state == PROV_WIRE_CONNECTION_FAILED && (unsigned)failure > PROV_WIRE_NETWORK_NOT_FOUND)) {
        return 0;
    }
    uint8_t ip_text[15];
    size_t ip_len = 0;
    size_t connected_len = 0;
    size_t response_len = 2;
    if (state == PROV_WIRE_CONNECTED) {
        ip_len = format_ipv4(ip_text, ipv4);
        connected_len = bytes_len(1, ip_len);
        response_len = bytes_len(11, connected_len);
    } else if (state == PROV_WIRE_CONNECTION_FAILED) {
        response_len += 2;
    }
    const size_t len = 2 + bytes_len(11, response_len);
    if (!out || len > cap) {
        return 0;
    }

    put_enum(&out, 1, 1);
    put_bytes_header(&out, 11, response_len);
    if (state == PROV_WIRE_CONNECTED) {
        put_bytes_header(&out, 11, connected_len);
        put_bytes(&out, 1, (struct prov_wire_span){ip_text, ip_len});
    } else {
        put_enum(&out, 2, (unsigned)state);
        if (state == PROV_WIRE_CONNECTION_FAILED) {
            // A oneof member must be present even for the default enum value.
            put_enum(&out, 10, (unsigned)failure);
        }
    }
    return len;
}
