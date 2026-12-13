#ifndef GAGENTS_I2C_H
#define GAGENTS_I2C_H

#include <stdint.h>

enum i2c_result {
    I2C_OK,
    I2C_NACK,
    I2C_TIMEOUT,
    I2C_BUS_ERROR,
};

// Initialize after the system timer. SDA is GPIO4 and SCL is GPIO5.
void i2c_init(void);
enum i2c_result i2c_probe(uint8_t address);
enum i2c_result i2c_read_register(uint8_t address, uint8_t reg, uint8_t *value);

#endif
