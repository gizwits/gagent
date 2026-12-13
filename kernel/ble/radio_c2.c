/*
 * SPDX-FileCopyrightText: 2015-2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 * Radio and clock setup follows ESP-IDF v6.0.1 C2 controller bt.c,
 * the C2 clock LL, and components/esp_phy/src/phy_init.c.
 */
#include "radio.h"
#include "controller_abi_c2.h"
#include "radio_hw.h"
#include "runtime.h"

#include "phy_init_data.h"

enum {
    RTC_HZ = 40000,
    MODEM_LP_TIMER_CONF = 0x6004d804,
    MODEM_LP_CLOCK_MASK = 0xfff,
    MODEM_LP_CLOCK_XTAL = BIT(2),
    MODEM_LP_CLOCK_DIV_SHIFT = 4,
    MODEM_ETM_CLK_CONF = 0x6004d810,
    MODEM_ETM_CLOCK_SELECT = BIT(0),
    MODEM_ETM_CLOCK_ACTIVE = BIT(1),
    MODEM_CLOCKS = 0x60026014,
    PHY_CLOCKS = 0xe0788f8f,
    PREVIOUS_CALIBRATION_INVALID = 1,
    BLE_MODE = 1,
};

extern int register_chipv7_phy(const esp_phy_init_data_t *, esp_phy_calibration_data_t *,
                              esp_phy_calibration_mode_t);
extern void phy_init_param_set(uint8_t combo_module);
extern void adv_stack_enableClearLegacyAdvVsCmd(bool enabled);
extern void chanSel_stack_enableSetCsaVsCmd(bool enabled);
extern void hci_stack_enableSetVsEvtMaskVsCmd(bool enabled);
extern void adv_stack_enableScanReqRxdVsEvent(bool enabled);
extern void conn_stack_enableChanMapUpdCompVsEvent(bool enabled);

static esp_phy_calibration_data_t calibration;

static _Noreturn void radio_clock_failed(void)
{
    ble_fail("C2 BBPLL calibration timeout");
}

static void modem_clock_init(void)
{
    const uint32_t divider = XTAL_MHZ * 1000000 / (5 * RTC_HZ) - 1;
    REG32(MODEM_LP_TIMER_CONF) = (REG32(MODEM_LP_TIMER_CONF) & ~MODEM_LP_CLOCK_MASK) |
                                (divider << MODEM_LP_CLOCK_DIV_SHIFT) | MODEM_LP_CLOCK_XTAL;
    REG32(MODEM_ETM_CLK_CONF) = (REG32(MODEM_ETM_CLK_CONF) & ~MODEM_ETM_CLOCK_SELECT) |
                               MODEM_ETM_CLOCK_ACTIVE;
}

static void radio_calibrate(void)
{
    REG32(MODEM_CLOCKS) |= PHY_CLOCKS;
    read_base_mac(calibration.mac);
    phy_init_param_set(1);
    ets_printf("BLE PHY: full RF calibration\r\n");
    int rc = register_chipv7_phy(&phy_init_data, &calibration, PHY_RF_CAL_FULL);
    if (rc != 0 && rc != PREVIOUS_CALIBRATION_INVALID) {
        ets_printf("BLE PHY calibration returned %d\r\n", rc);
        ble_fail("C2 PHY calibration");
    }
}

static void set_public_address(void)
{
    /* ESP-IDF's default four-address policy uses the base Wi-Fi MAC plus 2. */
    uint8_t mac[6];
    read_base_mac(mac);
    uint8_t controller_mac[6] = {mac[5] + 2, mac[4], mac[3], mac[2], mac[1], mac[0]};
    if (esp_ble_ll_set_public_addr(controller_mac) != 0) {
        ble_fail("C2 Controller public address");
    }
}

void c3_radio_start(void)
{
    struct c2_controller_config config = {
        .config_version = 0x20250310,
        .ble_ll_resolv_list_size = 4,
        .ble_hci_evt_hi_buf_count = 30,
        .ble_hci_evt_lo_buf_count = 8,
        .ble_ll_rsp_dup_list_count = 20,
        .ble_ll_adv_dup_list_count = 20,
        .rtc_freq = RTC_HZ,
        .ble_ll_sca = 60,
        .ble_ll_scan_phy_number = 1,
        .ble_ll_conn_def_auth_pyld_tmo = 3000,
        .ble_ll_jitter_usecs = 16,
        .ble_ll_sched_max_adv_pdu_usecs = 376,
        .ble_ll_sched_direct_adv_max_usecs = 502,
        .ble_ll_sched_adv_max_usecs = 852,
        .ble_scan_rsp_data_max_len = 31,
        .ble_ll_cfg_num_hci_cmd_pkts = 1,
        .ble_ll_ctrl_proc_timeout_ms = 40000,
        .nimble_max_connections = 1,
        .ble_whitelist_size = 12,
        .ble_acl_buf_size = 255,
        .ble_acl_buf_count = 24,
        .ble_hci_evt_buf_size = 70,
        .ble_multi_adv_instances = 1,
        .ble_ext_adv_max_size = 31,
        .controller_task_stack_size = 4096,
        .controller_task_prio = 23,
        .cca_rssi_thresh = 206,
        .main_xtal_freq = XTAL_MHZ,
        .version_num = (REG32(EFUSE_BASE_MAC_HIGH) >> 16) & 0xf,
        .scan_backoff_upperlimitmax = 256,
        .vhci_enabled = 1,
        .config_magic = 0x5a5aa5a5,
    };

    radio_clock_init();
    modem_clock_init();
    c2_register_controller_ext();
    (void)esp_ble_rom_func_ptr_init_all();
    c2_register_controller_npl();
    c2_controller_pools_init();
    c2_register_controller_coex();

    ets_printf("BLE controller: initializing\r\n");
    int rc = ble_controller_init(&config);
    if (rc != 0) {
        ets_printf("BLE Controller init returned %d\r\n", rc);
        ble_fail("C2 controller init");
    }
    c2_hci_prepare();
    ets_printf("BLE controller: initialized\r\n");
    radio_calibrate();
    ets_printf("BLE controller: PHY calibrated\r\n");
    bt_bb_v2_init_cmplx(1);
    /* The ROM setter also writes the PHY address slot, which needs the baseband clock. */
    set_public_address();
    adv_stack_enableClearLegacyAdvVsCmd(true);
    chanSel_stack_enableSetCsaVsCmd(true);
    hci_stack_enableSetVsEvtMaskVsCmd(true);
    adv_stack_enableScanReqRxdVsEvent(true);
    conn_stack_enableChanMapUpdCompVsEvent(true);
    if (ble_controller_enable(BLE_MODE) != 0) {
        ble_fail("C2 controller enable");
    }
    c2_wait_for_controller();
    ets_printf("BLE controller: enabled\r\n");
}
