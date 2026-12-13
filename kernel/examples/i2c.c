#include "kernel.h"
#include "platform.h"
#include "i2c.h"

_Static_assert(I2C_ADDR >= 0x08 && I2C_ADDR <= 0x77,
               "I2C_ADDR must be 0x08 through 0x77");
#ifdef I2C_REG
_Static_assert(I2C_REG >= 0 && I2C_REG <= 0xff, "I2C_REG must be a byte");
#endif

static KERNEL_TASK_STACK unsigned char i2c_stack[1024];

static char hex_digit(uint8_t digit)
{
    return (char)(digit < 10 ? '0' + digit : 'a' + digit - 10);
}

static void write_hex_byte(uint8_t value)
{
    char text[5];
    text[0] = '0';
    text[1] = 'x';
    text[2] = hex_digit(value >> 4);
    text[3] = hex_digit(value & 0xf);
    text[4] = '\0';
    uart_write(text);
}

static void write_i2c_error(enum i2c_result result)
{
    const char *text = "bus error\r\n";
    if (result == I2C_NACK) {
        text = "NACK\r\n";
    } else if (result == I2C_TIMEOUT) {
        text = "timeout\r\n";
    }
    uart_write(text);
}

static void run_i2c_round(void)
{
    uart_write("I2C addr ");
    write_hex_byte(I2C_ADDR);
    uart_write(": ");
    enum i2c_result result = i2c_probe(I2C_ADDR);
    if (result != I2C_OK) {
        write_i2c_error(result);
        return;
    }
    uart_write("ACK\r\n");

#ifdef I2C_REG
    uart_write("I2C reg ");
    write_hex_byte(I2C_REG);
    uart_write(": ");
    uint8_t value;
    result = i2c_read_register(I2C_ADDR, I2C_REG, &value);
    if (result == I2C_OK) {
        write_hex_byte(value);
        uart_write("\r\n");
    } else {
        write_i2c_error(result);
    }
#endif
}

static void i2c_task(void)
{
    for (;;) {
        run_i2c_round();
        kernel_sleep_ms(1000);
    }
}

void app_init(void)
{
    i2c_init();
    kernel_task_create(i2c_task, i2c_stack, sizeof(i2c_stack));
}
