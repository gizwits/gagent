#include <stdint.h>
#include <stdio.h>

#include "driver/i2c.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

enum {
    I2C_SPEED_HZ = 100000,
    I2C_TIMEOUT_MS = 10,
};

static const char *result_text(esp_err_t result)
{
    switch (result) {
    case ESP_OK:
        return "ACK";
    case ESP_FAIL:
        return "NACK";
    case ESP_ERR_TIMEOUT:
        return "timeout";
    default:
        return "bus error";
    }
}

static esp_err_t probe_address(TickType_t timeout)
{
    static _Alignas(void *) uint8_t buffer[I2C_LINK_RECOMMENDED_SIZE(1)];
    i2c_cmd_handle_t command = i2c_cmd_link_create_static(buffer, sizeof(buffer));
    if (command == NULL) {
        return ESP_ERR_NO_MEM;
    }
    ESP_ERROR_CHECK(i2c_master_start(command));
    ESP_ERROR_CHECK(i2c_master_write_byte(command,
                                         (CONFIG_GAGENTS_I2C_ADDRESS << 1) | I2C_MASTER_WRITE,
                                         true));
    ESP_ERROR_CHECK(i2c_master_stop(command));

    esp_err_t result = i2c_master_cmd_begin(I2C_NUM_0, command, timeout);
    i2c_cmd_link_delete_static(command);
    return result;
}

void app_main(void)
{
    const i2c_config_t config = {
        .mode = I2C_MODE_MASTER,
        .sda_io_num = GPIO_NUM_4,
        .scl_io_num = GPIO_NUM_5,
        .sda_pullup_en = false,
        .scl_pullup_en = false,
        .master.clk_speed = I2C_SPEED_HZ,
    };
    // The bundled legacy API distinguishes transaction timeouts from NACKs.
    ESP_ERROR_CHECK(i2c_param_config(I2C_NUM_0, &config));
    ESP_ERROR_CHECK(i2c_driver_install(I2C_NUM_0, I2C_MODE_MASTER, 0, 0, 0));

    const TickType_t timeout = pdMS_TO_TICKS(I2C_TIMEOUT_MS);

#ifdef CONFIG_GAGENTS_I2C_READ_REGISTER
    const uint8_t reg = CONFIG_GAGENTS_I2C_REGISTER;
#endif

    for (;;) {
        esp_err_t result = probe_address(timeout);
        printf("I2C addr 0x%02x: %s\n", (unsigned)CONFIG_GAGENTS_I2C_ADDRESS, result_text(result));

#ifdef CONFIG_GAGENTS_I2C_READ_REGISTER
        if (result == ESP_OK) {
            uint8_t value;
            // The driver sends a repeated START between the write and read.
            result = i2c_master_write_read_device(I2C_NUM_0, CONFIG_GAGENTS_I2C_ADDRESS,
                                                   &reg, 1, &value, 1, timeout);
            if (result == ESP_OK) {
                printf("I2C reg 0x%02x: 0x%02x\n", (unsigned)reg, (unsigned)value);
            } else {
                printf("I2C reg 0x%02x: %s\n", (unsigned)reg, result_text(result));
            }
        }
#endif

        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}
