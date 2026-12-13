#include "wifi_os.h"
#include "irq.h"
#include "radio_hw.h"
#include "runtime.h"

#include "esp_err.h"
#include "phy_init_data.h"
#include "phy_init_deps.h"
#include "soc/syscon_reg.h"

#ifdef GAGENTS_WIFI_C2_LP_CLOCK
#include "rom/rtc.h"
#include "soc/clk_tree_defs.h"
#include "soc/soc_caps.h"
#include "soc/system_reg.h"
#include "soc/timer_group_reg.h"
#endif

#include <string.h>

enum { PREVIOUS_CALIBRATION_INVALID = 1 };

extern void phy_wifi_enable_set(uint8_t enabled);
extern void phy_init_param_set(uint8_t combo);
extern int register_chipv7_phy(const esp_phy_init_data_t *, esp_phy_calibration_data_t *,
                              esp_phy_calibration_mode_t);

static esp_phy_calibration_data_t calibration;
static bool calibrated;

static _Noreturn void radio_clock_failed(void)
{
    wifi_fatal("bbpll_calibration", 0);
}

#ifdef GAGENTS_WIFI_C2_LP_CLOCK
enum {
    RTC_CAL_CYCLES = 1024,
    RTC_CAL_FRACTION_BITS = 19,
    RTC_CAL_TIMEOUT_XTAL_CYCLES = RTC_CAL_CYCLES << 10,
    RTC_CAL_POLL_INTERVAL_US = 10,
    RTC_CAL_POLL_LIMIT_US = RTC_CAL_TIMEOUT_XTAL_CYCLES / XTAL_MHZ + 1000,
    RTC_SLOW_CLK_SWITCH_US = 300,
};

static bool wait_rtc_calibration(void)
{
    for (unsigned elapsed = 0; elapsed < RTC_CAL_POLL_LIMIT_US; elapsed += RTC_CAL_POLL_INTERVAL_US) {
        if ((REG32(TIMG_RTCCALICFG_REG(0)) & TIMG_RTC_CALI_RDY) ||
            (REG32(TIMG_RTCCALICFG2_REG(0)) & TIMG_RTC_CALI_TIMEOUT)) {
            return true;
        }
        ets_delay_us(RTC_CAL_POLL_INTERVAL_US);
    }
    return false;
}

static uint32_t measure_rtc_slow_clock(void)
{
    const uint32_t control = TIMG_RTCCALICFG_REG(0);
    const uint32_t timeout = TIMG_RTCCALICFG2_REG(0);
    if (REG32(control) & TIMG_RTC_CALI_START_CYCLING) {
        // Let any previous calibration complete or time out before reconfiguring it.
        REG_SET_FIELD(timeout, TIMG_RTC_CALI_TIMEOUT_THRES, 1);
        if (!wait_rtc_calibration()) {
            wifi_fatal("rtc_clock_calibration", 1);
        }
    }

    const uint32_t config =
        (REG32(control) & ~(TIMG_RTC_CALI_CLK_SEL_M | TIMG_RTC_CALI_START_CYCLING |
                           TIMG_RTC_CALI_MAX_M | TIMG_RTC_CALI_START)) |
        (RTC_CAL_CYCLES << TIMG_RTC_CALI_MAX_S);
    REG32(control) = config; // RTC slow clock, one-shot.
    REG_SET_FIELD(timeout, TIMG_RTC_CALI_TIMEOUT_THRES, RTC_CAL_TIMEOUT_XTAL_CYCLES);
    REG32(control) = config | TIMG_RTC_CALI_START;
    ets_delay_us(RTC_CAL_CYCLES * 1000000u / SOC_CLK_RC_SLOW_FREQ_APPROX);

    uint32_t xtal_cycles = 0;
    if (wait_rtc_calibration() && (REG32(control) & TIMG_RTC_CALI_RDY)) {
        xtal_cycles = REG_GET_FIELD(TIMG_RTCCALICFG1_REG(0), TIMG_RTC_CALI_VALUE);
    }
    REG32(control) &= ~TIMG_RTC_CALI_START;
    if (!xtal_cycles) {
        wifi_fatal("rtc_clock_calibration", 2);
    }

    const uint32_t divider = XTAL_MHZ * RTC_CAL_CYCLES;
    return (uint32_t)((((uint64_t)xtal_cycles << RTC_CAL_FRACTION_BITS) + divider / 2 - 1) / divider);
}

static void wifi_low_power_clock_init(void)
{
    // Match the bootloader's repeated XTAL MHz encoding and preserve its ROM log flag.
    const bool quiet_rom = (REG32(RTC_XTAL_FREQ_REG) & RTC_DISABLE_ROM_LOG) == RTC_DISABLE_ROM_LOG;
    const uint32_t xtal = XTAL_MHZ | (uint32_t)quiet_rom;
    REG32(RTC_XTAL_FREQ_REG) = (xtal << 16) | xtal;

    // RC_SLOW selects zero in RTC_CNTL_ANA_CLK_RTC_SEL.
    REG32(RTC_CNTL_CLK_CONF_REG) &= ~(RTC_CNTL_ANA_CLK_RTC_SEL_M | RTC_CNTL_DIG_XTAL32K_EN);
    ets_delay_us(RTC_SLOW_CLK_SWITCH_US);
    REG32(RTC_SLOW_CLK_CAL_REG) = measure_rtc_slow_clock();

    const uint32_t source_mask =
        SYSTEM_LPCLK_SEL_XTAL32K | SYSTEM_LPCLK_SEL_XTAL | SYSTEM_LPCLK_SEL_8M | SYSTEM_LPCLK_SEL_RTC_SLOW;
    REG_SET_FIELD(SYSTEM_BT_LPCK_DIV_INT_REG, SYSTEM_BT_LPCK_DIV_NUM, 0);
    REG32(SYSTEM_BT_LPCK_DIV_FRAC_REG) =
        (REG32(SYSTEM_BT_LPCK_DIV_FRAC_REG) & ~source_mask) | SYSTEM_LPCLK_SEL_RTC_SLOW;
}

uint32_t wifi_low_power_clock_cal(void)
{
    return REG32(RTC_SLOW_CLK_CAL_REG) >> (RTC_CAL_FRACTION_BITS - SOC_WIFI_LIGHT_SLEEP_CLK_WIDTH);
}
#endif

void wifi_radio_init(void)
{
    radio_clock_init();
#ifdef GAGENTS_WIFI_C2_LP_CLOCK
    wifi_low_power_clock_init();
#endif
    REG32(SYSTEM_WIFI_CLK_EN_REG) =
        (REG32(SYSTEM_WIFI_CLK_EN_REG) & ~(SYSTEM_WIFI_CLK_UNUSED_BIT5 | SYSTEM_WIFI_CLK_UNUSED_BIT12)) |
        SYSTEM_WIFI_CLK_EN | SYSTEM_WIFI_CLK_RNG_EN;
}

void wifi_radio_enable(void)
{
    REG32(SYSTEM_WIFI_CLK_EN_REG) |= PHY_INIT_MODEM_CLOCK_REQUIRED_BITS;
    if (!calibrated) {
        read_base_mac(calibration.mac);
        phy_init_param_set(1);
        ets_printf("WIFI PHY_CALIBRATING\r\n");
        int rc = register_chipv7_phy(&phy_init_data, &calibration, PHY_RF_CAL_FULL);
        if (rc != 0 && rc != PREVIOUS_CALIBRATION_INVALID) {
            wifi_fatal("phy_calibration", rc);
        }
        calibrated = true;
        ets_printf("WIFI PHY_READY\r\n");
    }
    phy_wifi_enable_set(1);
}

void wifi_radio_disable(void)
{
    if (calibrated) {
        phy_wifi_enable_set(0);
    }
}

// The C2 Wi-Fi clock gate mask is zero. Keep the shared PHY clocks enabled.
void wifi_clock_on(void) {}
void wifi_clock_off(void) {}

void station_reset_mac(void)
{
    uint32_t flags = c3_irq_lock();
    REG32(SYSTEM_WIFI_RST_EN_REG) |= SYSTEM_MAC_RST;
    REG32(SYSTEM_WIFI_RST_EN_REG) &= ~SYSTEM_MAC_RST;
    c3_irq_unlock(flags);
}

int wifi_read_mac(uint8_t *mac, unsigned type)
{
    if (!mac || type > 1) {
        return ESP_ERR_INVALID_ARG;
    }
    read_base_mac(mac);
    if (type == 1) {
        ++mac[5];
    }
    return ESP_OK;
}

int wifi_phy_country(const char *country)
{
    // The single PHY init profile has no country-specific calibration data.
    (void)country;
    return ESP_OK;
}

uint32_t wifi_random(void)
{
    // Leave at least 16 APB clocks between successive words.
    ets_delay_us(1);
    return REG32(RNG_DATA_REG);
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
