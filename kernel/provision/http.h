#ifndef GAGENTS_PROVISION_HTTP_H
#define GAGENTS_PROVISION_HTTP_H

#include "protocol.h"

struct netif;

/* Bind port 80 to the SoftAP interface only. Invoke from the lwIP task. */
bool prov_http_start(struct prov_protocol *protocol, const struct netif *softap);

#endif
