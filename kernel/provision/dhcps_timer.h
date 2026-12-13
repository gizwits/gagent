#ifndef GAGENTS_PROVISION_DHCPS_TIMER_H
#define GAGENTS_PROVISION_DHCPS_TIMER_H

/* Apply to the pinned DHCP server translation unit only. The server's lease
 * accounting uses seconds, while the DHCP client needs its 60-second timer. */
#include "lwip/dhcp.h"
#undef DHCP_COARSE_TIMER_MSECS
#define DHCP_COARSE_TIMER_MSECS (DHCPS_COARSE_TIMER_SECS * 1000UL)

#endif
