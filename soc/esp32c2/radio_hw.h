/*
 * SPDX-FileCopyrightText: 2015-2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 * 26 MHz radio clock setup follows the ESP-IDF v6.0.1 C2 clock LL.
 */
#ifndef GAGENTS_SOC_ESP32C2_RADIO_HW_H
#define GAGENTS_SOC_ESP32C2_RADIO_HW_H

#include "peripherals.h"

enum {
    RTC_OPTIONS = 0x60008000,
    RTC_APB_FREQUENCY = 0x600080b0,
    BBPLL_POWER_DOWN = BIT(6) | BIT(8) | BIT(10),
    CPU_CLOCK_CONF = 0x600c0008,
    CPU_PLL_480_MHZ = BIT(2),
    CPU_PLL_DIV_MASK = 3,
    CPU_PLL_120_MHZ = 1,
    SYSTEM_CLOCK_CONF = 0x600c0058,
    CLOCK_SOURCE_MASK = 3 << 10,
    CLOCK_SOURCE_PLL = 1 << 10,
    CLOCK_XTAL_DIV_MASK = 0x3ff,
    ANALOG_CAL_CONTROL = 0x6004e840,
    ANALOG_BUS_CONTROL = 0x6004e844,
    ANALOG_BBPLL_DISABLE = BIT(17),
    BBPLL_CAL_DONE = BIT(24),
    BBPLL_STOP_FORCE_HIGH = BIT(2),
    BBPLL_STOP_FORCE_LOW = BIT(3),
    BBPLL_ANALOG_BLOCK = 0x66,
    BBPLL_ANALOG_HOST = 0,
    UART0_CLOCK_CONF = 0x60000078,
    UART_CLOCK_SOURCE_MASK = 3 << 20,
    UART_CLOCK_APB = 1 << 20,
    UART_BAUD = BOARD_UART_BAUD,
    APB_HZ = 40000000,
    XTAL_MHZ = BOARD_XTAL_HZ / 1000000,
    EFUSE_BASE_MAC_LOW = 0x60008840,
    EFUSE_BASE_MAC_HIGH = 0x60008844,
};

_Static_assert(XTAL_MHZ == 26, "C2 radio clock setup requires the 26 MHz board");

extern void ets_delay_us(uint32_t us);
extern void rom_i2c_writeReg(uint8_t, uint8_t, uint8_t, uint8_t);
extern void rom_i2c_writeReg_Mask(uint8_t, uint8_t, uint8_t, uint8_t, uint8_t, uint8_t);
extern void ets_update_cpu_frequency(uint32_t ticks_per_us);
extern void uart_tx_wait_idle(uint8_t uart);
extern void uart_div_modify(uint8_t uart, uint32_t divisor);

static _Noreturn void radio_clock_failed(void);

uint32_t rtc_clk_xtal_freq_get(void)
{
    return XTAL_MHZ;
}

static void configure_bbpll(void)
{
    REG32(RTC_OPTIONS) &= ~BBPLL_POWER_DOWN;
    REG32(ANALOG_BUS_CONTROL) &= ~ANALOG_BBPLL_DISABLE;
    REG32(CPU_CLOCK_CONF) |= CPU_PLL_480_MHZ;
    REG32(ANALOG_CAL_CONTROL) =
        (REG32(ANALOG_CAL_CONTROL) & ~BBPLL_STOP_FORCE_HIGH) | BBPLL_STOP_FORCE_LOW;

    /* C2 26 MHz XTAL to 480 MHz BBPLL. */
    rom_i2c_writeReg(BBPLL_ANALOG_BLOCK, BBPLL_ANALOG_HOST, 4, 0x6b);
    rom_i2c_writeReg(BBPLL_ANALOG_BLOCK, BBPLL_ANALOG_HOST, 2, 12);
    rom_i2c_writeReg(BBPLL_ANALOG_BLOCK, BBPLL_ANALOG_HOST, 3, 236);
    rom_i2c_writeReg_Mask(BBPLL_ANALOG_BLOCK, BBPLL_ANALOG_HOST, 5, 2, 0, 4);
    rom_i2c_writeReg_Mask(BBPLL_ANALOG_BLOCK, BBPLL_ANALOG_HOST, 5, 6, 4, 4);
    rom_i2c_writeReg(BBPLL_ANALOG_BLOCK, BBPLL_ANALOG_HOST, 6, 0x70);
    rom_i2c_writeReg_Mask(BBPLL_ANALOG_BLOCK, BBPLL_ANALOG_HOST, 9, 1, 0, 2);

    for (unsigned retry = 0; !(REG32(ANALOG_CAL_CONTROL) & BBPLL_CAL_DONE); ++retry) {
        if (retry == 1000) {
            radio_clock_failed();
        }
        ets_delay_us(10);
    }
    ets_delay_us(10);
    REG32(ANALOG_CAL_CONTROL) =
        (REG32(ANALOG_CAL_CONTROL) & ~BBPLL_STOP_FORCE_LOW) | BBPLL_STOP_FORCE_HIGH;
}

static void radio_clock_init(void)
{
    /* Leave the PLL alone if the ROM is already running the CPU from it. */
    if ((REG32(SYSTEM_CLOCK_CONF) & CLOCK_SOURCE_MASK) != CLOCK_SOURCE_PLL) {
        configure_bbpll();
    }
    uart_tx_wait_idle(0);
    REG32(CPU_CLOCK_CONF) = (REG32(CPU_CLOCK_CONF) & ~CPU_PLL_DIV_MASK) | CPU_PLL_120_MHZ;
    REG32(SYSTEM_CLOCK_CONF) =
        (REG32(SYSTEM_CLOCK_CONF) & ~(CLOCK_SOURCE_MASK | CLOCK_XTAL_DIV_MASK)) | CLOCK_SOURCE_PLL;
    REG32(RTC_APB_FREQUENCY) = ((APB_HZ >> 12) << 16) | (APB_HZ >> 12);
    ets_update_cpu_frequency(120);
    if ((REG32(UART0_CLOCK_CONF) & UART_CLOCK_SOURCE_MASK) == UART_CLOCK_APB) {
        uart_div_modify(0, (APB_HZ << 4) / UART_BAUD);
    }
}

static void read_base_mac(uint8_t mac[6])
{
    const uint32_t low = REG32(EFUSE_BASE_MAC_LOW);
    const uint32_t high = REG32(EFUSE_BASE_MAC_HIGH);
    mac[0] = (uint8_t)(high >> 8);
    mac[1] = (uint8_t)high;
    mac[2] = (uint8_t)(low >> 24);
    mac[3] = (uint8_t)(low >> 16);
    mac[4] = (uint8_t)(low >> 8);
    mac[5] = (uint8_t)low;
}

#endif
