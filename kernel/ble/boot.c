#include "ble_hw.h"

#ifdef GAGENTS_BLE_C2
extern void Cache_Disable_ICache(void);
extern void Cache_Enable_ICache(uint32_t autoload);
#else
extern uint32_t Cache_Suspend_ICache(void);
extern void Cache_Resume_ICache(uint32_t autoload);
#endif
extern void Cache_Invalidate_ICache_All(void);

extern const char __xip_offset[], __xip_bytes[], __mmu_page_size[];
extern const uint32_t __data_load[];
extern uint32_t __data_start[], __data_end[], __bss_start[], __bss_end[];

__attribute__((section(".text.boot")))
void boot_init(void)
{
    const uintptr_t page_size = (uintptr_t)__mmu_page_size;
    const uintptr_t first = (uintptr_t)__xip_offset / page_size;
    const uintptr_t count = ((uintptr_t)__xip_bytes + page_size - 1) / page_size;

#ifdef GAGENTS_BLE_C2
    Cache_Disable_ICache();
    REG32(CACHE_MMU_CONFIG) =
        (REG32(CACHE_MMU_CONFIG) & ~CACHE_MMU_PAGE_MASK) | CACHE_MMU_PAGE_64_KIB;
#else
    const uint32_t autoload = Cache_Suspend_ICache();
#endif
    for (uintptr_t page = 0; page < MMU_ENTRY_COUNT; ++page) {
        REG32(MMU_TABLE + page * sizeof(uint32_t)) =
            page < count ? first + page : MMU_INVALID;
    }
    REG32(CACHE_BUS_CONTROL) &= ~CACHE_SHUT_BUSES;
    Cache_Invalidate_ICache_All();
#ifdef GAGENTS_BLE_C2
    Cache_Enable_ICache(0);
#else
    Cache_Resume_ICache(autoload);
#endif
    __asm__ volatile ("fence.i" ::: "memory");

    const uint32_t *source = __data_load;
    for (volatile uint32_t *dest = __data_start; dest != __data_end; ++dest) {
        *dest = *source++;
    }
    for (volatile uint32_t *dest = __bss_start; dest != __bss_end; ++dest) {
        *dest = 0;
    }
}
