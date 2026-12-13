cmake_minimum_required(VERSION 3.22)

if(NOT GAGENTS_WORKLOAD MATCHES "^(hello|i2c|periodic|cli|concurrent|ble|wifi|wifi-ap)$")
    message(FATAL_ERROR "Select a workload with ./idf.sh build")
endif()
if(GAGENTS_WORKLOAD STREQUAL "wifi-ap" AND NOT IDF_TARGET MATCHES "^(esp32c3|esp32c2)$")
    message(FATAL_ERROR "Wi-Fi SoftAP is available on ESP32-C3 and ESP32-C2")
endif()

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
idf_build_set_property(MINIMAL_BUILD ON)
idf_build_set_property(GAGENTS_WORKLOAD "${GAGENTS_WORKLOAD}")

set(project_name gagents_c3)
if(IDF_TARGET STREQUAL "esp32c2")
    set(project_name gagents_c2)
endif()
project(${project_name} VERSION 1)
