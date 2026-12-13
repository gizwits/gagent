#ifndef GAGENTS_PROVISION_CRYPTO_COOPERATIVE_H
#define GAGENTS_PROVISION_CRYPTO_COOPERATIVE_H

#include "kernel.h"

/* Work per yield is determined by the public exponent width and window size. */
static inline void prov_crypto_yield(void)
{
    if (kernel_current_task()) {
        kernel_sleep_ms(0);
    }
}

#endif
