#include "http.h"
#include "wifi_os.h"

#include "lwip/tcp.h"

#include <string.h>

enum { HTTP_PORT = 80, HEADER_MAX = 1024, REPLY_HEADER_MAX = 160, POLL_TICKS = 10 };

static struct {
    struct prov_protocol *protocol;
    struct tcp_pcb *client;
    uint32_t cookie;
    enum prov_endpoint endpoint;
    size_t used, header_len, body_len;
    uint8_t request[HEADER_MAX + PROV_WIRE_FRAME_MAX];
    uint8_t reply[REPLY_HEADER_MAX + PROV_WIRE_FRAME_MAX];
} http;

static bool prefix(const uint8_t *start, const uint8_t *end, const char *expected)
{
    for (; start < end && *expected; ++start, ++expected) {
        unsigned byte = *start;
        if (byte >= 'A' && byte <= 'Z') {
            byte += 'a' - 'A';
        }
        if (byte != (uint8_t)*expected) {
            return false;
        }
    }
    return !*expected;
}

static bool decimal(const uint8_t *start, const uint8_t *end, uint32_t *result)
{
    uint32_t value = 0;
    if (start == end) {
        return false;
    }
    for (; start < end; ++start) {
        if (*start < '0' || *start > '9' || value > (UINT32_MAX - (*start - '0')) / 10) {
            return false;
        }
        value = value * 10 + (*start - '0');
    }
    *result = value;
    return true;
}

static const uint8_t *line_end(const uint8_t *start, const uint8_t *end)
{
    for (; end - start >= 2; ++start) {
        if (start[0] == '\r' && start[1] == '\n') {
            return start;
        }
    }
    return NULL;
}

static bool request_line(const uint8_t *line, size_t length, enum prov_endpoint *endpoint)
{
    static const struct {
        const char *path;
        enum prov_endpoint endpoint;
    } paths[] = {{"/proto-ver", PROV_ENDPOINT_VERSION}, {"/prov-session", PROV_ENDPOINT_SESSION},
                 {"/prov-config", PROV_ENDPOINT_CONFIG}, {"/prov-ctrl", PROV_ENDPOINT_CONTROL}};
    if (length < 14 || memcmp(line, "POST ", 5) || memcmp(line + length - 9, " HTTP/1.1", 9)) {
        return false;
    }
    for (size_t i = 0; i < sizeof(paths) / sizeof(paths[0]); ++i) {
        size_t path_len = strlen(paths[i].path);
        if (length == path_len + 14 && !memcmp(line + 5, paths[i].path, path_len)) {
            *endpoint = paths[i].endpoint;
            return true;
        }
    }
    return false;
}

static bool parse_headers(uint32_t *cookie)
{
    const uint8_t *end = http.request + http.header_len;
    const uint8_t *line = http.request;
    const uint8_t *next = line_end(line, end);
    if (!next || !request_line(line, (size_t)(next - line), &http.endpoint)) {
        return false;
    }
    bool have_length = false, have_cookie = false;
    for (line = next + 2; (next = line_end(line, end)) && next > line; line = next + 2) {
        if (prefix(line, next, "transfer-encoding:")) {
            return false;
        }
        bool length_field = prefix(line, next, "content-length:");
        bool cookie_field = prefix(line, next, "cookie:");
        if (!length_field && !cookie_field) {
            continue;
        }
        const uint8_t *value = line + (length_field ? 15 : 7);
        while (value < next && (*value == ' ' || *value == '\t')) {
            ++value;
        }
        if (length_field) {
            uint32_t length;
            if (have_length || !decimal(value, next, &length) || length > PROV_WIRE_FRAME_MAX) {
                return false;
            }
            http.body_len = length;
            have_length = true;
        } else {
            if (have_cookie || !prefix(value, next, "session=") || !decimal(value + 8, next, cookie)) {
                return false;
            }
            have_cookie = true;
        }
    }
    return have_length;
}

static void reset_connection(void)
{
    http.client = NULL;
    prov_zero(http.request, http.used);
    http.used = http.header_len = http.body_len = 0;
}

static err_t close_reply(struct tcp_pcb *pcb)
{
    tcp_err(pcb, NULL);
    tcp_recv(pcb, NULL);
    tcp_poll(pcb, NULL, 0);
    reset_connection();
    if (tcp_close(pcb) != ERR_OK) {
        tcp_abort(pcb);
        return ERR_ABRT;
    }
    return ERR_OK;
}

static uint8_t *append_text(uint8_t *out, const char *text)
{
    size_t length = strlen(text);
    memcpy(out, text, length);
    return out + length;
}

static uint8_t *append_decimal(uint8_t *out, uint32_t value)
{
    uint8_t digits[10];
    size_t count = 0;
    do {
        digits[count++] = '0' + value % 10;
        value /= 10;
    } while (value);
    while (count) {
        *out++ = digits[--count];
    }
    return out;
}

static err_t send_reply(struct tcp_pcb *pcb, size_t body_length, uint32_t cookie)
{
    uint8_t *out = append_text(http.reply, body_length ? "HTTP/1.1 200 OK\r\n" : "HTTP/1.1 400 Bad Request\r\n");
    out = append_text(out, "Connection: close\r\nContent-Type: application/octet-stream\r\nContent-Length: ");
    out = append_decimal(out, body_length);
    if (cookie) {
        out = append_text(out, "\r\nSet-Cookie: session=");
        out = append_decimal(out, cookie);
    }
    out = append_text(out, "\r\n\r\n");
    memmove(out, http.reply + REPLY_HEADER_MAX, body_length);
    size_t length = (size_t)(out - http.reply) + body_length;
    err_t written = tcp_write(pcb, http.reply, (uint16_t)length, TCP_WRITE_FLAG_COPY);
    prov_zero(http.reply, sizeof(http.reply));
    if (written != ERR_OK) {
        tcp_abort(pcb);
        return ERR_ABRT;
    }
    return close_reply(pcb);
}

static void http_error(void *arg, err_t error)
{
    (void)arg;
    (void)error;
    reset_connection();
}

static err_t http_poll(void *arg, struct tcp_pcb *pcb)
{
    (void)arg;
    tcp_abort(pcb);
    return ERR_ABRT;
}

static err_t http_recv(void *arg, struct tcp_pcb *pcb, struct pbuf *data, err_t error)
{
    (void)arg;
    if (!data || error != ERR_OK) {
        if (data) {
            pbuf_free(data);
        }
        return close_reply(pcb);
    }
    size_t received = data->tot_len;
    bool fits = received <= sizeof(http.request) - http.used;
    if (fits) {
        pbuf_copy_partial(data, http.request + http.used, (uint16_t)received, 0);
        http.used += received;
    }
    tcp_recved(pcb, (uint16_t)received);
    pbuf_free(data);
    if (!fits) {
        return send_reply(pcb, 0, 0);
    }

    if (!http.header_len) {
        size_t end = http.used < HEADER_MAX ? http.used : HEADER_MAX;
        size_t start = http.used - received;
        start = start > 3 ? start - 3 : 0;
        for (size_t i = start; i + 4 <= end; ++i) {
            if (!memcmp(http.request + i, "\r\n\r\n", 4)) {
                http.header_len = i + 4;
                break;
            }
        }
        if (!http.header_len) {
            return http.used >= HEADER_MAX ? send_reply(pcb, 0, 0) : ERR_OK;
        }
    }
    uint32_t cookie = 0;
    if (!parse_headers(&cookie) || http.used > http.header_len + http.body_len) {
        return send_reply(pcb, 0, 0);
    }
    if (http.used < http.header_len + http.body_len) {
        return ERR_OK;
    }
    uint32_t now = wifi_time_ms();
    prov_protocol_poll(http.protocol, now);
    uint32_t send_cookie = 0;
    if (!cookie || cookie != http.cookie) {
        struct prov_wire_session hello;
        bool fresh_session = http.endpoint == PROV_ENDPOINT_SESSION &&
            prov_wire_parse_session(http.request + http.header_len, http.body_len, &hello) &&
            hello.command == PROV_WIRE_SESSION_HELLO;
        if (fresh_session || (http.endpoint == PROV_ENDPOINT_VERSION &&
                              http.protocol->phase == PROV_SESSION_IDLE)) {
            uint32_t new_cookie = wifi_random();
            if (!new_cookie || new_cookie == http.cookie) {
                return send_reply(pcb, 0, 0);
            }
            // A freshly started app can recover an orphaned session on this single-client AP.
            prov_protocol_close(http.protocol, http.protocol->client);
            http.cookie = cookie = send_cookie = new_cookie;
        }
    }
    bool discovery = http.endpoint == PROV_ENDPOINT_VERSION;
    size_t length = discovery || (cookie && cookie == http.cookie)
                        ? prov_protocol_exchange(http.protocol, cookie ? cookie : 1, now, http.endpoint,
                                                 http.request + http.header_len, http.body_len,
                                                 http.reply + REPLY_HEADER_MAX)
                        : 0;
    return send_reply(pcb, length, length ? send_cookie : 0);
}

static err_t http_accept(void *arg, struct tcp_pcb *pcb, err_t error)
{
    (void)arg;
    (void)error;
    if (http.client) {
        tcp_abort(pcb);
        return ERR_ABRT;
    }
    http.client = pcb;
    tcp_recv(pcb, http_recv);
    tcp_err(pcb, http_error);
    tcp_poll(pcb, http_poll, POLL_TICKS);
    return ERR_OK;
}

bool prov_http_start(struct prov_protocol *protocol, const struct netif *softap)
{
    struct tcp_pcb *listener = tcp_new_ip_type(IPADDR_TYPE_V4);
    if (!listener) {
        return false;
    }
    tcp_bind_netif(listener, softap);
    if (tcp_bind(listener, netif_ip_addr4(softap), HTTP_PORT) != ERR_OK) {
        tcp_close(listener);
        return false;
    }
    struct tcp_pcb *bound = tcp_listen(listener);
    if (!bound) {
        tcp_close(listener);
        return false;
    }
    http.protocol = protocol;
    tcp_accept(bound, http_accept);
    return true;
}
