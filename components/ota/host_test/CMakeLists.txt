cmake_minimum_required(VERSION 3.16)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

# main compiles the ota sources and what they use directly, so no firmware component needs to be registered.
set(COMPONENTS main)

# The real FreeRTOS POSIX port, nvs_flash and esp_partition (linux flash emulation), as in the config suite: what an
# install leaves on flash and in the config is what the next boot reads. The esp_wifi, esp_netif and lwip mocks are only
# here for their headers.
list(APPEND EXTRA_COMPONENT_DIRS
     "$ENV{IDF_PATH}/tools/mocks/esp_wifi/"
     "$ENV{IDF_PATH}/tools/mocks/esp_netif/"
     "$ENV{IDF_PATH}/tools/mocks/lwip/"
     "${CMAKE_CURRENT_LIST_DIR}/../../../test/host_support")

project(ota_host_test)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/cxx_standard.cmake)

# glibc 2.42 (Ubuntu 26.04) pulls <linux/sockios.h> into <sys/ioctl.h>, so SIOCATMARK is already defined when lwip's
# sockets.h defines it again under a guard that only checks SIOCSHIWAT. The netdb mock includes both, and -Werror
# makes the redefinition a build failure. The mock is only here for esp_wifi_types.h's dependency chain.
idf_component_get_property(_lwip_mock lwip COMPONENT_LIB)
target_compile_options(${_lwip_mock} PRIVATE -Wno-error)
