cmake_minimum_required(VERSION 3.16)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

# Only build 'main'; it compiles the sources under test directly (see main/CMakeLists.txt).
set(COMPONENTS main)

# The real FreeRTOS POSIX port, for the mutex an update request is queued under. The esp_wifi, esp_netif and lwip mocks
# are only here for the headers OtaUpdateManager.cpp includes. Plus the shared host-test stand-ins (Logging.h,
# openshock_board.h).
list(APPEND EXTRA_COMPONENT_DIRS
     "$ENV{IDF_PATH}/tools/mocks/esp_wifi/"
     "$ENV{IDF_PATH}/tools/mocks/esp_netif/"
     "$ENV{IDF_PATH}/tools/mocks/lwip/"
     "${CMAKE_CURRENT_LIST_DIR}/../../../test/host_support")

project(ota_host_test)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/cxx_standard.cmake)

# See components/config/host_test/CMakeLists.txt: the netdb mock redefines SIOCATMARK on newer glibc.
idf_component_get_property(_lwip_mock lwip COMPONENT_LIB)
target_compile_options(${_lwip_mock} PRIVATE -Wno-error)
