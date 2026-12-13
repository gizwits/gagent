#ifndef GAGENTS_LWIP_OPTIONS_H
#define GAGENTS_LWIP_OPTIONS_H

#define NO_SYS                     1
#define SYS_LIGHTWEIGHT_PROT       0
#define LWIP_API                    0
#define LWIP_NETCONN                0
#define LWIP_SOCKET                 0
#ifdef GAGENTS_WIFI_SOFTAP
#define LWIP_DNS                    0
#define ESP_LWIP_DNS_TIMERS_ONDEMAND 0
#define ESP_DHCPS                   1
#define ETHARP_SUPPORT_STATIC_ENTRIES 1
#ifdef GAGENTS_WIFI_PROVISION
#define LWIP_DHCP                   1
#define LWIP_DHCP_DOES_ACD_CHECK    1
#define DHCP_DOES_ARP_CHECK         1
#define LWIP_IP_ACCEPT_UDP_PORT(port) ((port) == PP_NTOHS(67) || (port) == PP_NTOHS(68))
#else
#define LWIP_DHCP                   0
#define DHCP_DOES_ARP_CHECK         0
/* The pinned server shares the client timer's macro even without a client. */
#define DHCP_COARSE_TIMER_MSECS     1000UL
#define LWIP_IP_ACCEPT_UDP_PORT(port) ((port) == PP_NTOHS(67))
#endif
#else
#define LWIP_DNS                    1
#define DNS_MAX_SERVERS             1
#define DNS_MAX_RETRIES             1
#define LWIP_DHCP                   1
#define LWIP_DHCP_DOES_ACD_CHECK    1
#define DHCP_DOES_ARP_CHECK         1
#define ESP_LWIP_DNS_TIMERS_ONDEMAND 1
#endif
#define ESP_LWIP_DHCP_FINE_TIMERS_ONDEMAND 0
#define ESP_LWIP_IGMP_TIMERS_ONDEMAND 0
#define ESP_LWIP_MLD6_TIMERS_ONDEMAND 0
#ifdef GAGENTS_WIFI_PROVISION
#define LWIP_TCP                    1
#define TCP_QUEUE_OOSEQ             0
#else
#define LWIP_TCP                    0
#endif
#define LWIP_RAW                    0
#define LWIP_IPV4                   1
#define LWIP_IPV6                   0
#define LWIP_ARP                    1
#define LWIP_ICMP                   1
#define LWIP_UDP                    1
#define IP_REASSEMBLY               0
#define IP_FRAG                     0
#define MEM_ALIGNMENT               4
#define MEM_SIZE                    8192
#define MEMP_NUM_UDP_PCB            3
#ifdef GAGENTS_WIFI_PROVISION
/* SoftAP's DHCP server timer and the STA lease conflict probe can coexist. */
#define MEMP_NUM_SYS_TIMEOUT       (LWIP_NUM_SYS_TIMEOUT_INTERNAL + 2)
#else
#define MEMP_NUM_SYS_TIMEOUT       (LWIP_NUM_SYS_TIMEOUT_INTERNAL + 1)
#endif
#define PBUF_POOL_SIZE              8
#define LWIP_NETIF_HOSTNAME         0
#define LWIP_STATS                  0

#endif
