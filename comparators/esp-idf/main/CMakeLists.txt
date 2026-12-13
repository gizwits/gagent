idf_build_get_property(workload GAGENTS_WORKLOAD)

if(workload MATCHES "^(cli|concurrent)$")
    idf_component_register(SRCS cli.c "${GAGENTS_CLI_DIR}/cli.c"
        INCLUDE_DIRS "${GAGENTS_CLI_DIR}" PRIV_REQUIRES freertos esp_driver_uart heap)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE CLI_BOARD="${GAGENTS_CLI_BOARD}")
elseif(workload STREQUAL "i2c")
    idf_component_register(SRCS "${workload}.c" PRIV_REQUIRES freertos driver)
elseif(workload STREQUAL "ble")
    idf_component_register(SRCS ble.c PRIV_REQUIRES bt esp_rom freertos heap)
elseif(workload STREQUAL "wifi")
    idf_component_register(SRCS wifi.c PRIV_REQUIRES esp_wifi esp_event esp_netif
        esp_driver_uart esp_hw_support esp_rom freertos heap lwip)
    idf_component_get_property(lwip_dir lwip COMPONENT_DIR)
    idf_component_get_property(lwip_lib lwip COMPONENT_LIB)
    set_property(SOURCE "${lwip_dir}/lwip/src/core/dns.c" TARGET_DIRECTORY ${lwip_lib}
        APPEND PROPERTY COMPILE_DEFINITIONS DNS_MAX_RETRIES=1 udp_sendto=wifi_dns_send_query)
    # Keep IDF's final resolver slot empty and accept only the first DHCP DNS address.
    set_property(SOURCE "${lwip_dir}/lwip/src/core/ipv4/dhcp.c" TARGET_DIRECTORY ${lwip_lib}
        APPEND PROPERTY COMPILE_DEFINITIONS LWIP_DHCP_MAX_DNS_SERVERS=1)
elseif(workload STREQUAL "wifi-ap")
    idf_component_register(SRCS wifi-ap.c PRIV_REQUIRES esp_wifi esp_event esp_netif
        esp_driver_uart esp_rom freertos heap lwip)
else()
    idf_component_register(SRCS "${workload}.c" PRIV_REQUIRES freertos)
endif()

string(TOUPPER "${workload}" workload_symbol)
string(REPLACE "-" "_" workload_symbol "${workload_symbol}")
if(NOT CONFIG_GAGENTS_WORKLOAD_${workload_symbol})
    message(FATAL_ERROR "The sdkconfig workload must match GAGENTS_WORKLOAD=${workload}")
endif()
