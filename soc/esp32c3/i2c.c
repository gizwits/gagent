#include "i2c.h"
#include "board.h"
#include "peripherals.h"
#include "systimer.h"

#include <stdbool.h>

enum {
    I2C_PERIPHERAL_BIT = BIT(7),

    SDA_SIGNAL = 54,
    SCL_SIGNAL = 53,
    I2C_PINS = BIT(SDA_GPIO) | BIT(SCL_GPIO),
    GPIO_ENABLE_W1TS = 0x60004024,
    GPIO_IN = 0x6000403c,
    GPIO_PIN0 = 0x60004074,
    GPIO_INPUT_SELECT0 = 0x60004154,
    GPIO_OUTPUT_SELECT0 = 0x60004554,
    GPIO_INPUT_FROM_MATRIX = BIT(6),
    GPIO_OPEN_DRAIN = BIT(2),
    IO_MUX_GPIO0 = 0x60009004,
    IO_MUX_GPIO_FUNCTION = BIT(12),
    IO_MUX_DRIVE_DEFAULT = 2 << 10,
    IO_MUX_INPUT_ENABLE = BIT(9),

    I2C_BASE = 0x60013000,
    I2C_SCL_LOW = I2C_BASE + 0x00,
    I2C_CONTROL = I2C_BASE + 0x04,
    I2C_STATUS = I2C_BASE + 0x08,
    I2C_TIMEOUT_CONFIG = I2C_BASE + 0x0c,
    I2C_FIFO_CONFIG = I2C_BASE + 0x18,
    I2C_DATA = I2C_BASE + 0x1c,
    I2C_INT_RAW = I2C_BASE + 0x20,
    I2C_INT_CLEAR = I2C_BASE + 0x24,
    I2C_SDA_HOLD = I2C_BASE + 0x30,
    I2C_SDA_SAMPLE = I2C_BASE + 0x34,
    I2C_SCL_HIGH = I2C_BASE + 0x38,
    I2C_START_HOLD = I2C_BASE + 0x40,
    I2C_RESTART_SETUP = I2C_BASE + 0x44,
    I2C_STOP_HOLD = I2C_BASE + 0x48,
    I2C_STOP_SETUP = I2C_BASE + 0x4c,
    I2C_FILTER_CONFIG = I2C_BASE + 0x50,
    I2C_CLOCK_CONFIG = I2C_BASE + 0x54,
    I2C_COMMAND0 = I2C_BASE + 0x58,

    I2C_MASTER_OPEN_DRAIN = BIT(4) | BIT(1) | BIT(0),
    I2C_CONFIG_UPDATE = BIT(11),
    I2C_START_TRANSFER = BIT(5),
    I2C_BUS_BUSY = BIT(4),
    I2C_RX_FIFO_COUNT_MASK = 0x3f << 8,
    I2C_FIFO_RESET = BIT(13) | BIT(12),
    I2C_INT_NACK = BIT(10),
    I2C_INT_TIMEOUT = BIT(14) | BIT(13) | BIT(8),
    I2C_INT_FIFO_ERROR = BIT(12) | BIT(11) | BIT(6) | BIT(2),
    I2C_INT_COMPLETE = BIT(7),
    I2C_INT_ARBITRATION_LOST = BIT(5),
    I2C_INT_ALL = 0x3ffff,
    I2C_CLOCK_XTAL_ACTIVE = BIT(21),
    I2C_TIMEOUT_ENABLE = BIT(5),
    I2C_CONFIG_TIMEOUT_EXP = 16,
    I2C_FILTER_ENABLE = BIT(9) | BIT(8),
    I2C_FILTER_CYCLES = 7,

    I2C_CMD_RESTART = 6 << 11,
    I2C_CMD_WRITE_ACK = (1 << 11) | BIT(8),
    I2C_CMD_READ_NACK = (3 << 11) | BIT(10),
    I2C_CMD_STOP = 2 << 11,

    I2C_DEADLINE_TICKS = SOC_TIMER_HZ / 100,
};

static void reset_controller(void)
{
    REG32(PERIPHERAL_RESET) |= I2C_PERIPHERAL_BIT;
    REG32(PERIPHERAL_RESET) &= ~I2C_PERIPHERAL_BIT;
    REG32(I2C_CLOCK_CONFIG) = I2C_CLOCK_XTAL_ACTIVE;
    REG32(I2C_CONTROL) = I2C_MASTER_OPEN_DRAIN;

    // ESP32-C3 timing for 100 kHz from the board's 40 MHz XTAL.
    REG32(I2C_SCL_LOW) = 199;
    REG32(I2C_SCL_HIGH) = 102 | (98 << 9);
    REG32(I2C_SDA_HOLD) = 49;
    REG32(I2C_SDA_SAMPLE) = 99;
    REG32(I2C_START_HOLD) = 199;
    REG32(I2C_RESTART_SETUP) = 199;
    REG32(I2C_STOP_HOLD) = 199;
    REG32(I2C_STOP_SETUP) = 199;
    REG32(I2C_FILTER_CONFIG) = I2C_FILTER_ENABLE | (I2C_FILTER_CYCLES << 4) | I2C_FILTER_CYCLES;
    // 2^16 XTAL cycles allow about 1.64 ms of clock stretching.
    REG32(I2C_TIMEOUT_CONFIG) = I2C_TIMEOUT_ENABLE | I2C_CONFIG_TIMEOUT_EXP;
    REG32(I2C_CONTROL) = I2C_MASTER_OPEN_DRAIN | I2C_CONFIG_UPDATE;
}

static void configure_pin(unsigned gpio, unsigned signal)
{
    REG32(GPIO_PIN0 + 4 * gpio) = GPIO_OPEN_DRAIN;
    REG32(GPIO_OUTPUT_SELECT0 + 4 * gpio) = signal;
    REG32(GPIO_INPUT_SELECT0 + 4 * signal) = GPIO_INPUT_FROM_MATRIX | gpio;
    // External pull-ups set the idle level on both bus lines.
    REG32(IO_MUX_GPIO0 + 4 * gpio) = IO_MUX_GPIO_FUNCTION | IO_MUX_DRIVE_DEFAULT | IO_MUX_INPUT_ENABLE;
    REG32(GPIO_ENABLE_W1TS) = BIT(gpio);
}

void i2c_init(void)
{
    REG32(PERIPHERAL_CLOCK_ENABLE) |= I2C_PERIPHERAL_BIT;
    reset_controller();
    configure_pin(SDA_GPIO, SDA_SIGNAL);
    configure_pin(SCL_GPIO, SCL_SIGNAL);
}

static bool bus_is_idle(void)
{
    return (REG32(I2C_STATUS) & I2C_BUS_BUSY) == 0
        && (REG32(GPIO_IN) & I2C_PINS) == I2C_PINS;
}

static bool deadline_expired(uint32_t start)
{
    return (uint32_t)(systimer_ticks() - start) >= I2C_DEADLINE_TICKS;
}

static enum i2c_result wait_for_transfer(uint32_t start)
{
    do {
        uint32_t events = REG32(I2C_INT_RAW);
        if (events & I2C_INT_TIMEOUT) {
            break;
        }
        if (events & (I2C_INT_FIFO_ERROR | I2C_INT_ARBITRATION_LOST)) {
            reset_controller();
            return I2C_BUS_ERROR;
        }
        // An ACK mismatch generates an automatic STOP. Let it release the bus.
        if (events & (I2C_INT_NACK | I2C_INT_COMPLETE) && bus_is_idle()) {
            return (events & I2C_INT_NACK) ? I2C_NACK : I2C_OK;
        }
    } while (!deadline_expired(start));

    reset_controller();
    return I2C_TIMEOUT;
}

static enum i2c_result transfer(uint8_t address, uint8_t reg, uint8_t *value)
{
    uint32_t start = systimer_ticks();
    while (!bus_is_idle()) {
        if (deadline_expired(start)) {
            reset_controller();
            return I2C_TIMEOUT;
        }
    }

    REG32(I2C_FIFO_CONFIG) = I2C_FIFO_RESET;
    REG32(I2C_FIFO_CONFIG) = 0;  // FIFO mode, both FIFOs out of reset.
    REG32(I2C_INT_CLEAR) = I2C_INT_ALL;
    REG32(I2C_DATA) = (uint32_t)address << 1;
    REG32(I2C_COMMAND0) = I2C_CMD_RESTART;

    if (value) {
        REG32(I2C_DATA) = reg;
        REG32(I2C_DATA) = ((uint32_t)address << 1) | 1;
        REG32(I2C_COMMAND0 + 4) = I2C_CMD_WRITE_ACK | 2;
        REG32(I2C_COMMAND0 + 8) = I2C_CMD_RESTART;
        REG32(I2C_COMMAND0 + 12) = I2C_CMD_WRITE_ACK | 1;
        REG32(I2C_COMMAND0 + 16) = I2C_CMD_READ_NACK | 1;
        REG32(I2C_COMMAND0 + 20) = I2C_CMD_STOP;
    } else {
        REG32(I2C_COMMAND0 + 4) = I2C_CMD_WRITE_ACK | 1;
        REG32(I2C_COMMAND0 + 8) = I2C_CMD_STOP;
    }

    REG32(I2C_CONTROL) = I2C_MASTER_OPEN_DRAIN | I2C_CONFIG_UPDATE;
    REG32(I2C_CONTROL) = I2C_MASTER_OPEN_DRAIN | I2C_START_TRANSFER;
    enum i2c_result result = wait_for_transfer(start);
    if (result == I2C_OK && value) {
        if ((REG32(I2C_STATUS) & I2C_RX_FIFO_COUNT_MASK) != BIT(8)) {
            reset_controller();
            return I2C_BUS_ERROR;
        }
        *value = (uint8_t)REG32(I2C_DATA);
    }
    return result;
}

enum i2c_result i2c_probe(uint8_t address)
{
    return transfer(address, 0, 0);
}

enum i2c_result i2c_read_register(uint8_t address, uint8_t reg, uint8_t *value)
{
    return transfer(address, reg, value);
}
