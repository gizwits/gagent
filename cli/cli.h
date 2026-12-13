#ifndef GAGENTS_CLI_H
#define GAGENTS_CLI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { CLI_MAX_LINE = 64 };

struct cli {
    char line[CLI_MAX_LINE];
    void (*write)(const char *bytes, size_t length);
    size_t length;
    bool skip_lf;
    bool invalid_ascii;
};

void cli_start(struct cli *cli, void (*write)(const char *, size_t));
void cli_receive(struct cli *cli, uint8_t byte, uint64_t uptime_ms);

#endif
