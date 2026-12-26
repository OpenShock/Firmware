cmake_minimum_required(VERSION 3.16)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

# Only build 'main'; core's sources are compiled straight into it (no firmware
# component needs to be linked).
set(COMPONENTS main)

# ESP-IDF's CMock mocks for the APIs the network code calls, with callbacks (host_fakes.cpp)
# that route to a small simulation: an event loop, the APs in range, two interfaces and lwIP's
# DNS server list. Plus the shared host-test stand-ins (Logging.h, openshock_board.h,
# CONFIG_OPENSHOCK_*).
list(APPEND EXTRA_COMPONENT_DIRS
     "$ENV{IDF_PATH}/tools/mocks/freertos/"
     "$ENV{IDF_PATH}/tools/mocks/esp_event/"
     "$ENV{IDF_PATH}/tools/mocks/esp_timer/"
     "$ENV{IDF_PATH}/tools/mocks/esp_wifi/"
     "$ENV{IDF_PATH}/tools/mocks/esp_netif/"
     "$ENV{IDF_PATH}/tools/mocks/lwip/"
     "${CMAKE_CURRENT_LIST_DIR}/../../../test/host_support")

project(core_host_test)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/cxx_standard.cmake)

# The lwip mock redefines SIOCATMARK on newer glibc (see components/config/host_test/CMakeLists.txt)
idf_component_get_property(_lwip_mock lwip COMPONENT_LIB)
target_compile_options(${_lwip_mock} PRIVATE -Wno-error)
