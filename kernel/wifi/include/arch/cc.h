#ifndef GAGENTS_LWIP_CC_H
#define GAGENTS_LWIP_CC_H

#include "wifi_os.h"

#define LWIP_NO_CTYPE_H 1
#define LWIP_PLATFORM_DIAG(message) ((void)0)
#define LWIP_PLATFORM_ASSERT(message) wifi_fatal(message, 0)
#define LWIP_RAND() wifi_random()

#endif
