#include "utils/common.h"
#include "wifi_os.h"
#include "platform.h"

int os_get_time(struct os_time *time)
{
    uint64_t now = (uint64_t)wifi_time_us();
    time->sec = now / 1000000;
    time->usec = (suseconds_t)(now % 1000000);
    return 0;
}

unsigned long os_random(void)
{
    return wifi_random();
}

int os_get_random(unsigned char *bytes, size_t length)
{
    return wifi_random_bytes(bytes, length);
}


void os_sleep(os_time_t seconds, os_time_t micros)
{
    uint64_t ticks = (seconds * 1000000 + micros) * (PLATFORM_TICKS_PER_MS / 1000);
    kernel_sleep_until(kernel_now_ticks() + ticks);
}

struct wps_sm_funcs *wps_get_wps_sm_cb(void)
{
    return NULL;
}
