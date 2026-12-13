#ifndef GAGENTS_SOC_TIMER_CONFIG_H
#define GAGENTS_SOC_TIMER_CONFIG_H

enum {
    SOC_TIMER_BITS = 52,
    // The ESP32-C2 SYSTIMER clock source is XTAL with a fixed 2.5 divider.
    SOC_TIMER_HZ = (BOARD_XTAL_HZ / 5) * 2,
};

#endif
