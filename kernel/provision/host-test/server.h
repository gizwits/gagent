#include "../protocol.h"

void host_init(void);
unsigned host_crypto_yields(void);
size_t host_exchange(enum prov_endpoint endpoint, const uint8_t *request, size_t length,
                     uint8_t response[PROV_WIRE_FRAME_MAX]);
void host_station_failed(enum prov_failure reason);
void host_dhcp_timeout(void);
void host_got_ipv4(void);
