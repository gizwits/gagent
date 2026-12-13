#include "wifi_os.h"
#include "dhcpserver/dhcpserver.h"
#include "lwip/acd.h"
#include "lwip/dhcp.h"
#include "lwip/init.h"
#include "lwip/prot/dhcp.h"
#include "lwip/tcp.h"
#include "lwip/timeouts.h"
#include "netif/ethernet.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

static uint32_t now_ms;

uint32_t sys_now(void)
{
    return now_ms;
}

uint32_t wifi_random(void)
{
    return 153689473;
}

_Noreturn void wifi_fatal(const char *message, int error)
{
    fprintf(stderr, "%s, code=%d\n", message, error);
    exit(1);
}

static err_t sink(struct netif *n, struct pbuf *p)
{
    (void)n;
    (void)p;
    return ERR_OK;
}

static err_t init_interface(struct netif *n)
{
    n->name[0] = 't';
    n->name[1] = 's';
    n->hwaddr_len = 6;
    n->hwaddr[0] = 2;
    n->mtu = 1500;
    n->flags = NETIF_FLAG_BROADCAST | NETIF_FLAG_ETHARP | NETIF_FLAG_ETHERNET;
    n->output = etharp_output;
    n->linkoutput = sink;
    return ERR_OK;
}

static unsigned timers(void)
{
    unsigned count = 0;
    for (const struct sys_timeo *timer = *sys_timeouts_get_next_timeout(); timer; timer = timer->next) {
        ++count;
    }
    return count;
}

int main(void)
{
    struct netif ap, sta;
    ip4_addr_t ap_ip, mask;
    ip_addr_t remote;
    IP4_ADDR(&ap_ip, 192, 168, 4, 1);
    IP4_ADDR(&mask, 255, 255, 255, 0);
    IP_ADDR4(&remote, 192, 168, 4, 2);
    lwip_init();
    assert(timers() == 3);
    assert(netif_add(&ap, &ap_ip, &mask, &ap_ip, NULL, init_interface, ethernet_input));
    netif_set_up(&ap);
    netif_set_link_up(&ap);
    dhcps_t *server = dhcps_new();
    assert(server && dhcps_start(server, &ap, ap_ip) == ERR_OK);
    assert(timers() == 4);

    struct tcp_pcb *tcp = tcp_new();
    assert(tcp);
    tcp_bind_netif(tcp, &ap);
    assert(tcp_connect(tcp, &remote, 80, NULL) == ERR_OK);
    assert(timers() == 5);

    assert(netif_add(&sta, IP4_ADDR_ANY4, IP4_ADDR_ANY4, IP4_ADDR_ANY4, NULL,
                    init_interface, ethernet_input));
    netif_set_up(&sta);
    netif_set_link_up(&sta);
    assert(dhcp_start(&sta) == ERR_OK);
    struct dhcp *client = netif_dhcp_data(&sta);
    IP4_ADDR(&client->offered_ip_addr, 192, 168, 1, 2);
    client->offered_sn_mask = mask;
    client->offered_t0_lease = 3600;
    client->state = DHCP_STATE_CHECKING;
    client->tries = 0;
    assert(acd_start(&sta, &client->acd, client->offered_ip_addr) == ERR_OK);
    assert(timers() == 6);

    now_ms += 500;
    sys_check_timeouts();
    assert(timers() == 6);
    now_ms += 500;
    sys_check_timeouts();
    assert(timers() == 5);
    assert(dhcp_supplied_address(&sta));
    assert(ip4_addr_eq(netif_ip4_addr(&sta), &client->offered_ip_addr));

    dhcp_release_and_stop(&sta);
    dhcp_cleanup(&sta);
    tcp_abort(tcp);
    dhcps_stop(server, &ap);
    dhcps_delete(server);
    netif_remove(&sta);
    netif_remove(&ap);
    puts("Actual lwIP stack reached 6 concurrent timers, checked both probes, and bound the STA lease.");
    return 0;
}
