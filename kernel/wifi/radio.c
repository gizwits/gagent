#include "wifi_os.h"
#include "../ble/radio.h"
#include "irq.h"
#include "peripherals.h"
#include "runtime.h"

#include "esp_err.h"
#include "phy_init_data.h"

#include <string.h>

enum {
    MODEM_POWER = 0x60008088,
    MODEM_ISOLATION = 0x6000808c,
    MODEM_CLOCKS = 0x60026014,
    MODEM_RESET = 0x60026018,
    MODEM_POWER_DOWN = BIT(11) | BIT(17),
    MODEM_ISOLATE = BIT(22) | BIT(28),
    MODEM_BOOT_RESET = 0x2a1f,
    MODEM_WIFI_MAC_RESET = BIT(2),
    MODEM_COMMON_CLOCKS = 0x78078f,
    MODEM_MAC_CLOCK = BIT(6),
    RNG_CLOCK = BIT(15),
    RNG_DATA = 0x600260b0,
    PREVIOUS_CALIBRATION_INVALID = 1,
};

extern void phy_init_param_set(uint8_t combo);
extern void phy_bbpll_en_usb(bool enabled);
extern int register_chipv7_phy(const esp_phy_init_data_t *, esp_phy_calibration_data_t *,
                              esp_phy_calibration_mode_t);

static esp_phy_calibration_data_t calibration;
static bool calibrated;

void wifi_radio_init(void)
{
    c3_radio_clock_init();
    REG32(MODEM_POWER) &= ~MODEM_POWER_DOWN;
    ets_delay_us(10);
    REG32(MODEM_CLOCKS) |= MODEM_COMMON_CLOCKS | RNG_CLOCK;
    REG32(MODEM_RESET) |= MODEM_BOOT_RESET;
    REG32(MODEM_RESET) &= ~MODEM_BOOT_RESET;
    REG32(MODEM_ISOLATION) &= ~MODEM_ISOLATE;
}

void wifi_radio_enable(void)
{
    if (!calibrated) {
        c3_read_base_mac(calibration.mac);
        phy_init_param_set(1);
        phy_bbpll_en_usb(true);
        ets_printf("WIFI PHY_CALIBRATING\r\n");
        int rc = register_chipv7_phy(&phy_init_data, &calibration, PHY_RF_CAL_FULL);
        if (rc != 0 && rc != PREVIOUS_CALIBRATION_INVALID) {
            wifi_fatal("phy_calibration", rc);
        }
        calibrated = true;
        ets_printf("WIFI PHY_READY\r\n");
    }
    phy_wifi_enable_set(1);
    // Restore the MAC clock after calibration so the HAL reset can complete.
    REG32(MODEM_CLOCKS) |= MODEM_MAC_CLOCK;
}

void wifi_radio_disable(void)
{
    // Keep the foreground RF configuration clocked and its calibration in RAM.
    if (calibrated) {
        phy_wifi_enable_set(0);
    }
}

void wifi_clock_on(void) {}
void wifi_clock_off(void) {}

void station_reset_mac(void)
{
    // C3 PERIPH_WIFI_MODULE uses SYSTEM_WIFIMAC_RST for the explicit reset.
    uint32_t flags = c3_irq_lock();
    REG32(MODEM_RESET) |= MODEM_WIFI_MAC_RESET;
    REG32(MODEM_RESET) &= ~MODEM_WIFI_MAC_RESET;
    c3_irq_unlock(flags);
}

int wifi_read_mac(uint8_t *mac, unsigned type)
{
    if (!mac || type > 1) {
        return ESP_ERR_INVALID_ARG;
    }
    c3_read_base_mac(mac);
    if (type == 1) { // ESP_MAC_WIFI_SOFTAP in the C3 factory address allocation
        ++mac[5];
    }
    return ESP_OK;
}

int wifi_phy_country(const char *country)
{
    // The fixed single PHY initial-data profile has no country-specific blob.
    (void)country;
    return ESP_OK;
}

uint32_t wifi_random(void)
{
    // 80 MHz CPU/APB. Wait at least 16 APB clocks between returned words.
    ets_delay_us(1);
    return REG32(RNG_DATA);
}

int wifi_random_bytes(uint8_t *bytes, size_t length)
{
    while (length) {
        uint32_t word = wifi_random();
        size_t count = length < sizeof(word) ? length : sizeof(word);
        memcpy(bytes, &word, count);
        bytes += count;
        length -= count;
    }
    return 0;
}
