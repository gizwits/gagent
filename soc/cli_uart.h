#ifndef GAGENTS_CLI_UART_H
#define GAGENTS_CLI_UART_H

#include <stddef.h>
#include "peripherals.h"

static inline void cli_uart_init(void)
{
    enum {
        UART0_CONF0 = 0x60000020,
        UART_RX_FIFO_RESET = BIT(17),
        UART0_RX_MATRIX = 0x6000416c,
        UART_RX_USE_MATRIX = BIT(6),
        IO_MUX_FUNCTION_MASK = 7u << 12,
        IO_MUX_INPUT_ENABLE = BIT(9),
    };

    // Keep the ROM baud and framing. Enable the pad's direct UART RX input.
    REG32(UART0_RX_IO_MUX) = (REG32(UART0_RX_IO_MUX) & ~IO_MUX_FUNCTION_MASK) | IO_MUX_INPUT_ENABLE;
    REG32(UART0_RX_MATRIX) &= ~UART_RX_USE_MATRIX;
    REG32(UART0_CONF0) |= UART_RX_FIFO_RESET;
    REG32(UART0_CONF0) &= ~UART_RX_FIFO_RESET;
}

static inline int cli_uart_read(void)
{
    const uint32_t rx_count_mask = 0x3ff;
    if (!(REG32(UART0_STATUS) & rx_count_mask)) {
        return -1;
    }
    return (uint8_t)REG32(UART0_FIFO);
}

static inline void cli_uart_write(const char *bytes, size_t length)
{
    for (size_t i = 0; i < length; ++i) {
        while (((REG32(UART0_STATUS) >> UART_TX_COUNT_SHIFT) & UART_TX_COUNT_MASK)
               >= UART_FIFO_CAPACITY) {
        }
        REG32(UART0_FIFO) = (uint8_t)bytes[i];
    }
}

#endif
