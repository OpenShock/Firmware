cmake_minimum_required(VERSION 3.16)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

# Only build 'main'; it compiles the core sources under test directly (see main/CMakeLists.txt). core's wifi config
# section is tested in components/config/host_test, together with the store it is kept in.
set(COMPONENTS main)

# The freertos and esp_wifi mocks (the latter for the real <esp_wifi_types.h>, which has no linux implementation; it in
# turn needs the esp_netif and lwip mocks), and the shared host-test stand-ins (Logging.h, openshock_board.h,
# CONFIG_OPENSHOCK_*).
list(APPEND EXTRA_COMPONENT_DIRS
     "$ENV{IDF_PATH}/tools/mocks/freertos/"
     "$ENV{IDF_PATH}/tools/mocks/esp_wifi/"
     "$ENV{IDF_PATH}/tools/mocks/esp_netif/"
     "$ENV{IDF_PATH}/tools/mocks/lwip/"
     "${CMAKE_CURRENT_LIST_DIR}/../../../test/host_support")

project(core_host_test)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/cxx_standard.cmake)

# See components/config/host_test/CMakeLists.txt: the netdb mock redefines SIOCATMARK on newer glibc.
idf_component_get_property(_lwip_mock lwip COMPONENT_LIB)
target_compile_options(${_lwip_mock} PRIVATE -Wno-error)
