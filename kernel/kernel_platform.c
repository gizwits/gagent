#include "platform.h"
#include "peripherals.h"

enum {
    SYSTIMER_HIGH_MASK = BIT(PLATFORM_TIMER_BITS - 32) - 1,
};

extern const char __rodata_start[], __rodata_end[], IRAM_TO_DRAM[];

void platform_init(void)
{
    stop_boot_watchdogs();
    systimer_init();
}

uint64_t platform_now_ticks(void)
{
    systimer_snapshot();
    const uint32_t high = REG32(SYSTIMER_UNIT0_VALUE_HIGH) & SYSTIMER_HIGH_MASK;
    const uint32_t low = REG32(SYSTIMER_UNIT0_VALUE_LOW);
    return ((uint64_t)high << 32) | low;
}

uint32_t systimer_ticks(void)
{
    systimer_snapshot();
    return REG32(SYSTIMER_UNIT0_VALUE_LOW);
}

void uart_write(const char *text)
{
    const uintptr_t address = (uintptr_t)text;
    if (address >= (uintptr_t)__rodata_start && address < (uintptr_t)__rodata_end) {
        text = (const char *)(address - (uintptr_t)IRAM_TO_DRAM);
    }

    uart_write_bytes(text);
}
