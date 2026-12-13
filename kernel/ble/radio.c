/*
 * ESP32-C3 radio bring-up based on ESP-IDF v6.0.1
 * (8c19b156084a0753687347cca1f5355782893533), components/bt/controller/esp32c3/bt.c
 * and components/esp_phy/src/phy_init.c. The BBPLL values are the C3 40 MHz
 * XTAL / 480 MHz PLL configuration in components/esp_hal_clock/esp32c3.
 *
 * SPDX-FileCopyrightText: 2015-2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */
#include "radio.h"
#include "controller_abi.h"
#include "peripherals.h"
#include "runtime.h"

#include "phy_init_data.h"

#ifdef GAGENTS_PROVISION_COEX
#include "../provision/coexist.h"
#endif

enum {
    RTC_OPTIONS = 0x60008000,
    RTC_APB_FREQUENCY = 0x600080bc,
    BBPLL_POWER_DOWN = BIT(6) | BIT(8) | BIT(10),
    CPU_CLOCK_CONF = 0x600c0008,
    CPU_PLL_480_MHZ = BIT(2),
    CPU_PLL_DIV_MASK = 3,
    SYSTEM_CLOCK_CONF = 0x600c0058,
    CLOCK_SOURCE_MASK = 3 << 10,
    CLOCK_SOURCE_PLL = 1 << 10,
    CLOCK_XTAL_DIV_MASK = 0x3ff,
    ANALOG_CAL_CONTROL = 0x6000e040,
    ANALOG_BUS_CONTROL = 0x6000e044,
    ANALOG_BBPLL_DISABLE = BIT(17),
    BBPLL_STOP_FORCE_HIGH = BIT(2),
    BBPLL_STOP_FORCE_LOW = BIT(3),
    BBPLL_ANALOG_BLOCK = 0x66,
    BBPLL_ANALOG_HOST = 0,
    UART0_CLOCK_CONF = 0x60000078,
    UART_CLOCK_SOURCE_MASK = 3 << 20,
    UART_CLOCK_APB = 1 << 20,
    APB_HZ = 80000000,
    MODEM_POWER = 0x60008088,
    MODEM_ISOLATION = 0x6000808c,
    MODEM_CLOCKS = 0x60026014,
    MODEM_RESET = 0x60026018,
    MODEM_POWER_DOWN = BIT(11) | BIT(17),
    MODEM_ISOLATE = BIT(22) | BIT(28),
    MODEM_RESET_ON_POWER_UP = 0x2a1f,
    BT_RESET = BIT(3) | BIT(9) | BIT(10) | BIT(11) | BIT(12) | BIT(13),
    PHY_CLOCKS = 0x788f8f,
    BT_BASEBAND_CLOCK = BIT(11),
    BT_LINK_CONTROLLER_CLOCKS = BIT(16) | BIT(17),
    EFUSE_BASE_MAC_LOW = 0x60008844,
    EFUSE_BASE_MAC_HIGH = 0x60008848,
    PREVIOUS_CALIBRATION_INVALID = 1, /* ESP_CAL_DATA_CHECK_FAIL */
    BTDM_BLE_MODE = 1,
};

extern struct btdm_osi controller_osi;
extern int register_chipv7_phy(const esp_phy_init_data_t *, esp_phy_calibration_data_t *,
                              esp_phy_calibration_mode_t);
extern void phy_init_param_set(uint8_t combo_module);
extern void phy_bbpll_en_usb(bool enabled);
extern void rom_i2c_writeReg(uint8_t, uint8_t, uint8_t, uint8_t);
extern void rom_i2c_writeReg_Mask(uint8_t, uint8_t, uint8_t, uint8_t, uint8_t, uint8_t);
extern void ets_update_cpu_frequency(uint32_t ticks_per_us);
extern void uart_tx_wait_idle(uint8_t uart);
extern void uart_div_modify(uint8_t uart, uint32_t divisor);

static void radio_clock_init(void)
{
    REG32(RTC_OPTIONS) &= ~BBPLL_POWER_DOWN;
    REG32(ANALOG_BUS_CONTROL) &= ~ANALOG_BBPLL_DISABLE;
    REG32(CPU_CLOCK_CONF) = (REG32(CPU_CLOCK_CONF) & ~CPU_PLL_DIV_MASK) | CPU_PLL_480_MHZ;
    REG32(ANALOG_CAL_CONTROL) =
        (REG32(ANALOG_CAL_CONTROL) & ~BBPLL_STOP_FORCE_HIGH) | BBPLL_STOP_FORCE_LOW;

    rom_i2c_writeReg(BBPLL_ANALOG_BLOCK, BBPLL_ANALOG_HOST, 4, 0x6b); /* Mode */
    rom_i2c_writeReg(BBPLL_ANALOG_BLOCK, BBPLL_ANALOG_HOST, 2, 0x50); /* Ref div, DCHGP */
    rom_i2c_writeReg(BBPLL_ANALOG_BLOCK, BBPLL_ANALOG_HOST, 3, 8);    /* Feedback div */
    rom_i2c_writeReg_Mask(BBPLL_ANALOG_BLOCK, BBPLL_ANALOG_HOST, 5, 2, 0, 0);
    rom_i2c_writeReg_Mask(BBPLL_ANALOG_BLOCK, BBPLL_ANALOG_HOST, 5, 6, 4, 0);
    rom_i2c_writeReg(BBPLL_ANALOG_BLOCK, BBPLL_ANALOG_HOST, 6, 0x93); /* DCUR, DLREF, DHREF */
    rom_i2c_writeReg_Mask(BBPLL_ANALOG_BLOCK, BBPLL_ANALOG_HOST, 9, 1, 0, 2);
    rom_i2c_writeReg_Mask(BBPLL_ANALOG_BLOCK, BBPLL_ANALOG_HOST, 6, 5, 4, 2);
    rom_i2c_writeReg_Mask(BBPLL_ANALOG_BLOCK, BBPLL_ANALOG_HOST, 6, 7, 6, 1);

    uart_tx_wait_idle(0);
    REG32(SYSTEM_CLOCK_CONF) =
        (REG32(SYSTEM_CLOCK_CONF) & ~(CLOCK_SOURCE_MASK | CLOCK_XTAL_DIV_MASK)) | CLOCK_SOURCE_PLL;
    REG32(RTC_APB_FREQUENCY) = ((APB_HZ >> 12) << 16) | (APB_HZ >> 12);
    ets_update_cpu_frequency(80);
    if ((REG32(UART0_CLOCK_CONF) & UART_CLOCK_SOURCE_MASK) == UART_CLOCK_APB) {
        uart_div_modify(0, (APB_HZ << 4) / 115200);
    }
}

#ifdef GAGENTS_WIFI_STATION
void c3_radio_clock_init(void)
{
    radio_clock_init();
}
#endif

void c3_read_base_mac(uint8_t mac[6])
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

static void radio_power_on(void)
{
#ifdef GAGENTS_PROVISION_COEX
    // Provisioning has already powered and calibrated the shared Wi-Fi/BT PHY.
    REG32(MODEM_CLOCKS) |= BT_BASEBAND_CLOCK | BT_LINK_CONTROLLER_CLOCKS;
#else
    REG32(MODEM_POWER) &= ~MODEM_POWER_DOWN;
    ets_delay_us(10);
    REG32(MODEM_CLOCKS) |= PHY_CLOCKS | BT_LINK_CONTROLLER_CLOCKS;
    REG32(MODEM_RESET) |= MODEM_RESET_ON_POWER_UP;
    REG32(MODEM_RESET) &= ~MODEM_RESET_ON_POWER_UP;
    REG32(MODEM_ISOLATION) &= ~MODEM_ISOLATE;
#endif
    REG32(MODEM_RESET) |= BT_RESET;
    REG32(MODEM_RESET) &= ~BT_RESET;
}

#ifndef GAGENTS_PROVISION_COEX
static esp_phy_calibration_data_t calibration;

static void radio_calibrate(void)
{
    c3_read_base_mac(calibration.mac);
    phy_init_param_set(1);
    ets_printf("BLE PHY: enabling BBPLL USB clock\r\n");
    phy_bbpll_en_usb(true);
    ets_printf("BLE PHY: full RF calibration\r\n");
    int rc = register_chipv7_phy(&phy_init_data, &calibration, PHY_RF_CAL_FULL);
    /* Full calibration also produces new data when the input has no checksum. */
    if (rc != 0 && rc != PREVIOUS_CALIBRATION_INVALID) {
        ets_printf("BLE PHY calibration returned %d\r\n", rc);
        ble_fail("PHY calibration");
    }
}
#endif

void c3_radio_start(void)
{
    struct btdm_config config = {
        .magic = 0x5a5aa5a5,
        .version = 0x02509280,
        .controller_task_stack_size = 4096,
        .controller_task_prio = 23,
        .bluetooth_mode = BTDM_BLE_MODE,
        .ble_max_act = 3,
        .ble_adv_dup_filt_max = 30,
        .hci_tl_type = 1,
        .txpwr_dft = 11,
        .cfg_mask = 1,
        .normal_adv_size = 100,
        .mesh_adv_size = 100,
        .hw_target_code = 0x01010000,
        .slave_ce_len_min = 5,
        .cca_thresh = 75,
        .ble_chan_ass_en = 1,
        .ble_ping_en = 1,
        .connect_en = true,
        .adv_en = true,
    };

#ifndef GAGENTS_PROVISION_COEX
    radio_clock_init();
#endif
    radio_power_on();
    btdm_controller_rom_data_init();
    if (btdm_osi_funcs_register(&controller_osi) != 0) {
        ble_fail("OSI registration");
    }
#ifdef GAGENTS_PROVISION_COEX
    if (coex_init() != 0) {
        ble_fail("radio coexistence init");
    }
#endif
    if (!btdm_lpclk_select_src(0) || !btdm_lpclk_set_div(40)) {
        ble_fail("BTDM low-power clock");
    }

    ets_printf("BLE controller: initializing\r\n");
    int rc = btdm_controller_init(&config);
    if (rc != 0) {
        ets_printf("BLE BTDM init returned %d\r\n", rc);
        ble_fail("controller init");
    }
    ets_printf("BLE controller: initialized\r\n");
#ifdef GAGENTS_PROVISION_COEX
    if (coex_enable() != 0) {
        ble_fail("radio coexistence enable");
    }
#else
    radio_calibrate();
    ets_printf("BLE controller: PHY calibrated\r\n");
    /* Reassert the link clocks after the shared PHY initialization. */
    REG32(MODEM_CLOCKS) |= BT_LINK_CONTROLLER_CLOCKS;
#endif
    sdk_config_extend_set_pll_track(false);
    if (btdm_controller_enable(BTDM_BLE_MODE) != 0) {
        ble_fail("controller enable");
    }
    coex_pti_v2();
    ets_printf("BLE controller: enabled\r\n");
}
