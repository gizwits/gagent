#include <assert.h>
#include <stddef.h>
#include <stdint.h>

static volatile uint32_t *mock_register(uint32_t address);
#define REG32(address) (*mock_register(address))
#include "../../soc/esp32c3/i2c.c"

// Exercise the production driver with synthetic GPIO, timer and interrupt state.
enum { REGISTER_BASE = 0x60004000, READ_VALUE = 0x60 };

static uint32_t registers[(PERIPHERAL_RESET - REGISTER_BASE) / 4 + 1];
static uint32_t transmitted[3];
static size_t transmitted_count;
static bool fifo_write_pending;
static bool transfer_started;
static uint32_t ticks;
static uint32_t case_start;

static uint32_t *register_slot(uint32_t address)
{
    assert(address >= REGISTER_BASE && address <= PERIPHERAL_RESET);
    assert(address % 4 == 0);
    return &registers[(address - REGISTER_BASE) / 4];
}

static volatile uint32_t *mock_register(uint32_t address)
{
    // The next MMIO access sees the value assigned to the FIFO lvalue.
    if (fifo_write_pending) {
        assert(transmitted_count < sizeof(transmitted) / sizeof(transmitted[0]));
        transmitted[transmitted_count++] = *register_slot(I2C_DATA);
    }
    if (address == I2C_INT_RAW && !transfer_started) {
        assert(*register_slot(I2C_CONTROL) & I2C_START_TRANSFER);
        transfer_started = true;
        *register_slot(I2C_DATA) = READ_VALUE;
    }
    fifo_write_pending = address == I2C_DATA && !transfer_started;
    return register_slot(address);
}

uint32_t systimer_ticks(void)
{
    ticks += 16000;
    assert(ticks - case_start < 320000);
    return ticks;
}

static void prepare_bus(uint32_t interrupts, bool lines_high, unsigned rx_count)
{
    *register_slot(GPIO_IN) = lines_high ? I2C_PINS : 0;
    *register_slot(I2C_STATUS) = rx_count << 8;
    *register_slot(I2C_INT_RAW) = interrupts;
    transmitted_count = 0;
    transfer_started = false;
    case_start = ticks;
}

static void expect_commands(const uint32_t *commands, size_t count)
{
    for (size_t i = 0; i < count; ++i) {
        assert(*register_slot(I2C_COMMAND0 + (uint32_t)i * 4) == commands[i]);
    }
}

int main(void)
{
    const uint8_t address = 0x76;
    const uint8_t reg = 0xd0;
    const uint32_t probe_commands[] = {0x3000, 0x0901, 0x1000};
    const uint32_t read_commands[] = {0x3000, 0x0902, 0x3000, 0x0901, 0x1c01, 0x1000};
    i2c_init();

    prepare_bus(I2C_INT_COMPLETE, true, 0);
    assert(i2c_probe(address) == I2C_OK);
    expect_commands(probe_commands, sizeof(probe_commands) / sizeof(probe_commands[0]));
    assert(transmitted_count == 1 && transmitted[0] == 0xec);

    prepare_bus(I2C_INT_COMPLETE, true, 1);
    uint8_t value = 0;
    assert(i2c_read_register(address, reg, &value) == I2C_OK);
    assert(value == READ_VALUE);
    expect_commands(read_commands, sizeof(read_commands) / sizeof(read_commands[0]));
    assert(transmitted_count == 3);
    assert(transmitted[0] == 0xec && transmitted[1] == 0xd0 && transmitted[2] == 0xed);

    prepare_bus(I2C_INT_NACK, true, 0);
    assert(i2c_probe(address) == I2C_NACK);

    ticks = UINT32_MAX - 32000;
    prepare_bus(0, false, 0);
    assert(i2c_probe(address) == I2C_TIMEOUT);
    assert(!transfer_started);
    assert(ticks - case_start >= I2C_DEADLINE_TICKS);

    prepare_bus(0, true, 0);
    assert(i2c_probe(address) == I2C_TIMEOUT);
    assert(transfer_started);
    assert(ticks - case_start >= I2C_DEADLINE_TICKS);

    prepare_bus(1u << 8, true, 0);
    assert(i2c_probe(address) == I2C_TIMEOUT);
    assert(*register_slot(I2C_CONTROL) == (I2C_MASTER_OPEN_DRAIN | I2C_CONFIG_UPDATE));

    prepare_bus(I2C_INT_COMPLETE, true, 0);
    assert(i2c_probe(address) == I2C_OK);
    return 0;
}
