#ifndef GAGENTS_SOC_PERIPHERALS_H
#define GAGENTS_SOC_PERIPHERALS_H

#include <stdint.h>
#include "timer_config.h"

#define REG32(address) (*(volatile uint32_t *)(uintptr_t)(address))
#define BIT(index) (UINT32_C(1) << (index))

enum {
    RTC_WDT_CONFIG = 0x60008084,
    RTC_WDT_PROTECT = 0x6000809c,
    SUPER_WDT_CONFIG = 0x600080a0,
    SUPER_WDT_PROTECT = 0x600080a4,
    MAIN_WDT_CONFIG = 0x6001f048,
    MAIN_WDT_PROTECT = 0x6001f064,
    WDT_KEY = 0x50d83aa1,
    SUPER_WDT_KEY = 0x8f1d312a,
    WDT_ENABLE = BIT(31),
    RTC_WDT_FLASH_BOOT = BIT(12),
    MAIN_WDT_FLASH_BOOT = BIT(14),
    SUPER_WDT_AUTO_FEED = BIT(31),

    UART0_FIFO = 0x60000000,
    UART0_STATUS = 0x6000001c,
    UART0_RX_IO_MUX = 0x60009050, // GPIO19
    UART_TX_COUNT_SHIFT = 16,
    UART_TX_COUNT_MASK = 0x3ff,
    UART_FIFO_CAPACITY = 128,

    PERIPHERAL_CLOCK_ENABLE = 0x600c0010,
    PERIPHERAL_RESET = 0x600c0018,
    SYSTIMER_PERIPHERAL_BIT = BIT(29),
    SYSTIMER_CONFIG = 0x60023000,
    SYSTIMER_UNIT0_OP = 0x60023004,
    SYSTIMER_UNIT0_VALUE_HIGH = 0x60023040,
    SYSTIMER_UNIT0_VALUE_LOW = 0x60023044,
    SYSTIMER_REGISTER_CLOCK = BIT(31),
    SYSTIMER_UNIT0_ENABLE = BIT(30),
    SYSTIMER_UPDATE = BIT(30),
    SYSTIMER_VALUE_VALID = BIT(29),
};

static inline void stop_boot_watchdogs(void)
{
    REG32(RTC_WDT_PROTECT) = WDT_KEY;
    REG32(RTC_WDT_CONFIG) &= ~(WDT_ENABLE | RTC_WDT_FLASH_BOOT);
    REG32(RTC_WDT_PROTECT) = 0;

    REG32(MAIN_WDT_PROTECT) = WDT_KEY;
    REG32(MAIN_WDT_CONFIG) &= ~(WDT_ENABLE | MAIN_WDT_FLASH_BOOT);
    REG32(MAIN_WDT_PROTECT) = 0;

    REG32(SUPER_WDT_PROTECT) = SUPER_WDT_KEY;
    REG32(SUPER_WDT_CONFIG) |= SUPER_WDT_AUTO_FEED;
    REG32(SUPER_WDT_PROTECT) = 0;
}

static inline void systimer_init(void)
{
    REG32(PERIPHERAL_CLOCK_ENABLE) |= SYSTIMER_PERIPHERAL_BIT;
    REG32(PERIPHERAL_RESET) &= ~SYSTIMER_PERIPHERAL_BIT;
    REG32(SYSTIMER_CONFIG) |= SYSTIMER_REGISTER_CLOCK | SYSTIMER_UNIT0_ENABLE;
}

static inline void systimer_snapshot(void)
{
    // Clear the previous valid flag while requesting a fresh snapshot.
    REG32(SYSTIMER_UNIT0_OP) = SYSTIMER_UPDATE | SYSTIMER_VALUE_VALID;
    while (!(REG32(SYSTIMER_UNIT0_OP) & SYSTIMER_VALUE_VALID)) {
    }
}

static inline void uart_write_bytes(const char *text)
{
    // Keep the UART0 settings established by the ROM at boot.
    while (*text != '\0') {
        while (((REG32(UART0_STATUS) >> UART_TX_COUNT_SHIFT) & UART_TX_COUNT_MASK)
               >= UART_FIFO_CAPACITY) {
        }
        REG32(UART0_FIFO) = (unsigned char)*text++;
    }
}

#endif
