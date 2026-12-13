#!/bin/bash
set -euo pipefail

script_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
repo_dir=$(CDPATH= cd -- "$script_dir/../../.." && pwd)
cd "$repo_dir"
idf_source="${IDF_SOURCE:-$HOME/.espressif/v6.0.1/esp-idf}"
lwip="$idf_source/components/lwip"
src="$lwip/lwip/src"
out=build/provision-timer-host
mkdir -p "$out"
python3 kernel/wifi/check_sources.py "$idf_source" esp32c3

common=(-DGAGENTS_WIFI_SOFTAP -DGAGENTS_WIFI_PROVISION -DLWIP_TESTMODE=1
        -DLWIP_DONT_PROVIDE_BYTEORDER_FUNCTIONS
        -Ikernel/wifi -Ikernel/wifi/include -I"$src/include" -I"$lwip/include/apps"
        -include string.h -include stdio.h)
cc "${common[@]}" -DCONFIG_LWIP_DHCPS=1 -DCONFIG_LWIP_DHCPS_LEASE_UNIT=60 \
    -DCONFIG_LWIP_DHCPS_MAX_STATION_NUM=1 -DCONFIG_LWIP_DHCPS_REPORT_CLIENT_HOSTNAME=0 \
    -include kernel/provision/dhcps_timer.h -c "$lwip/apps/dhcpserver/dhcpserver.c" -o "$out/dhcps.o"
cc "${common[@]}" "$script_dir/dhcp_timeouts.c" "$out/dhcps.o" "$lwip/port/acd_dhcp_check.c" \
    "$src"/core/{init,def,inet_chksum,ip,mem,memp,netif,pbuf,stats,sys,timeouts,udp,tcp,tcp_in,tcp_out}.c \
    "$src"/core/ipv4/{dhcp,etharp,icmp,ip4,ip4_addr}.c "$src/netif/ethernet.c" -o "$out/dhcp-timeouts"
"$out/dhcp-timeouts"
