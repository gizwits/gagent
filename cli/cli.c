#include "cli.h"

#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#define CLI_SOC CONFIG_IDF_TARGET
#define CLI_BAUD CONFIG_ESP_CONSOLE_UART_BAUDRATE
#endif

#define STRINGIFY_(value) #value
#define STRINGIFY(value) STRINGIFY_(value)

static const char *literal(const char *text)
{
#ifdef IRAM_TO_DRAM_OFFSET
    // The ROM image loads literals in IRAM. Read them through the data bus.
    return (const char *)((uintptr_t)text - IRAM_TO_DRAM_OFFSET);
#else
    return text;
#endif
}

#define SEND(cli, text) (cli)->write(literal(text), sizeof(text) - 1)

static bool is_command(const struct cli *cli, const char *name, size_t length)
{
    if (cli->length < length || (cli->length > length && cli->line[length] != ' ')) {
        return false;
    }
    name = literal(name);
    for (size_t i = 0; i < length; ++i) {
        if (cli->line[i] != name[i]) {
            return false;
        }
    }
    return true;
}

#define IS_COMMAND(cli, name) is_command(cli, name, sizeof(name) - 1)

static void echo(struct cli *cli)
{
    char response[CLI_MAX_LINE + 1];
    response[0] = 'O';
    response[1] = 'K';
    response[2] = ' ';
    size_t end = 3;
    for (size_t i = sizeof("echo ") - 1; i < cli->length; ++i) {
        response[end++] = cli->line[i];
    }
    response[end++] = '\r';
    response[end++] = '\n';
    cli->write(response, end);
}

static unsigned decimal_step(uint64_t *value)
{
    // Divide each 32-bit half by ten without a 64-bit runtime dependency.
    const uint32_t high = (uint32_t)(*value >> 32);
    const uint32_t low = (uint32_t)*value;
    // 2^32 = 10 * 429496729 + 6.
    const uint32_t remainder = high % 10;
    const uint32_t tail = remainder * 6 + low % 10;
    const uint32_t low_quotient = remainder * UINT32_C(429496729) + low / 10 + tail / 10;
    *value = ((uint64_t)(high / 10) << 32) | low_quotient;
    return tail % 10;
}

static void uptime(struct cli *cli, uint64_t milliseconds)
{
    enum { PREFIX_BYTES = sizeof("OK uptime_ms=") - 1 };
    char response[PREFIX_BYTES + 20 + 2];
    size_t start = sizeof(response) - 2;
    response[start] = '\r';
    response[start + 1] = '\n';
    do {
        response[--start] = (char)('0' + decimal_step(&milliseconds));
    } while (milliseconds);
    start -= PREFIX_BYTES;
    const char *text = literal("OK uptime_ms=");
    for (size_t i = 0; i < PREFIX_BYTES; ++i) {
        response[start + i] = text[i];
    }
    cli->write(response + start, sizeof(response) - start);
}

static void reply(struct cli *cli, uint64_t uptime_ms)
{
    if (cli->length > CLI_MAX_LINE) {
        SEND(cli, "ERR line-too-long\r\n");
    } else if (cli->invalid_ascii) {
        SEND(cli, "ERR invalid-ascii\r\n");
    } else if (IS_COMMAND(cli, "echo")) {
        if (cli->length <= sizeof("echo ") - 1) {
            SEND(cli, "ERR arguments\r\n");
        } else {
            echo(cli);
        }
    } else if (IS_COMMAND(cli, "help")) {
        if (cli->length != sizeof("help") - 1) {
            SEND(cli, "ERR arguments\r\n");
        } else {
            SEND(cli, "OK help | echo <text> | info | uptime\r\n");
        }
    } else if (IS_COMMAND(cli, "info")) {
        if (cli->length != sizeof("info") - 1) {
            SEND(cli, "ERR arguments\r\n");
        } else {
            SEND(cli, "OK board=" CLI_BOARD " soc=" CLI_SOC " baud=" STRINGIFY(CLI_BAUD) "\r\n");
        }
    } else if (IS_COMMAND(cli, "uptime")) {
        if (cli->length != sizeof("uptime") - 1) {
            SEND(cli, "ERR arguments\r\n");
        } else {
            uptime(cli, uptime_ms);
        }
    } else {
        SEND(cli, "ERR unknown-command\r\n");
    }
}

void cli_start(struct cli *cli, void (*write)(const char *, size_t))
{
    cli->write = write;
    cli->length = 0;
    cli->skip_lf = false;
    cli->invalid_ascii = false;
    SEND(cli, "ready\r\n");
}

void cli_receive(struct cli *cli, uint8_t byte, uint64_t uptime_ms)
{
    const bool skip_lf = cli->skip_lf;
    cli->skip_lf = byte == '\r';
    if (skip_lf && byte == '\n') {
        return;
    }
    if (byte == '\r' || byte == '\n') {
        reply(cli, uptime_ms);
        cli->length = 0;
        cli->invalid_ascii = false;
        return;
    }
    if (cli->length < CLI_MAX_LINE) {
        cli->line[cli->length] = (char)byte;
        if ((byte < ' ' && byte != '\t') || byte > '~') {
            cli->invalid_ascii = true;
        }
    }
    // Saturate at 65 and consume the rest of the line before replying.
    if (cli->length <= CLI_MAX_LINE) {
        ++cli->length;
    }
}
