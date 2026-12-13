#include "peripherals.h"

#ifdef APP_PERIODIC
#include "periodic.h"
#endif

#ifdef I2C_ADDR
#include "i2c.h"
#include "systimer.h"

_Static_assert(I2C_ADDR >= 0x08 && I2C_ADDR <= 0x77, "I2C_ADDR must be 0x08 through 0x77");
#ifdef I2C_REG
_Static_assert(I2C_REG >= 0 && I2C_REG <= 0xff, "I2C_REG must be a byte");
#endif
#endif

#if defined(I2C_ADDR) || defined(APP_PERIODIC)
static void uart_write_literal(const char *text)
{
    // ROM loads the strings in IRAM. Read them via the data bus alias.
    uart_write_bytes((const char *)((uintptr_t)text - IRAM_TO_DRAM_OFFSET));
}
#endif

#ifdef I2C_ADDR
static char hex_digit(uint8_t digit)
{
    return (char)(digit < 10 ? '0' + digit : 'a' + digit - 10);
}

static void uart_write_hex_byte(uint8_t value)
{
    const char text[] = {'0', 'x', hex_digit(value >> 4), hex_digit(value & 0xf), '\0'};
    uart_write_bytes(text);
}

static void uart_write_i2c_error(enum i2c_result result)
{
    const char *text = "bus error\r\n";
    if (result == I2C_NACK) {
        text = "NACK\r\n";
    } else if (result == I2C_TIMEOUT) {
        text = "timeout\r\n";
    }
    uart_write_literal(text);
}

static void i2c_run_example(void)
{
    uart_write_literal("I2C addr ");
    uart_write_hex_byte(I2C_ADDR);
    uart_write_literal(": ");
    enum i2c_result result = i2c_probe(I2C_ADDR);
    if (result != I2C_OK) {
        uart_write_i2c_error(result);
        return;
    }
    uart_write_literal("ACK\r\n");

#ifdef I2C_REG
    uart_write_literal("I2C reg ");
    uart_write_hex_byte(I2C_REG);
    uart_write_literal(": ");
    uint8_t value;
    result = i2c_read_register(I2C_ADDR, I2C_REG, &value);
    if (result == I2C_OK) {
        uart_write_hex_byte(value);
        uart_write_literal("\r\n");
    } else {
        uart_write_i2c_error(result);
    }
#endif
}
#endif

#ifndef I2C_ADDR
static
#endif
uint32_t systimer_ticks(void)
{
    systimer_snapshot();
    return REG32(SYSTIMER_UNIT0_VALUE_LOW);
}

_Noreturn void firmware_main(void)
{
#if !defined(I2C_ADDR) && !defined(APP_PERIODIC)
    static const char message[] = "hello world\r\n";
    // ROM loads the string alongside code in IRAM. Read it via the data bus alias.
    const char *text = (const char *)((uintptr_t)message - IRAM_TO_DRAM_OFFSET);
#endif

    stop_boot_watchdogs();
    systimer_init();
#ifdef APP_PERIODIC
    periodic_run(systimer_ticks, uart_write_literal, SOC_TIMER_HZ);
#else
#ifdef I2C_ADDR
    i2c_init();
#endif

    for (;;) {
#ifdef I2C_ADDR
        i2c_run_example();
#else
        uart_write_bytes(text);
#endif
        uint32_t start = systimer_ticks();
        // Unsigned subtraction handles rollover of the lower 32 bits.
        while ((uint32_t)(systimer_ticks() - start) < SOC_TIMER_HZ) {
        }
    }
#endif
}
