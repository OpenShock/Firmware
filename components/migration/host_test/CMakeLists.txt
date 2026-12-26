cmake_minimum_required(VERSION 3.16)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

# main compiles the sources under test directly, so no firmware component needs to be registered.
set(COMPONENTS main)

# No freertos mock: ESP-IDF's real FreeRTOS POSIX port, nvs_flash and esp_partition (linux flash emulation), as in
# components/config/host_test. Plus the shared host-test stand-ins (Logging.h, openshock_board.h).
list(APPEND EXTRA_COMPONENT_DIRS
     "${CMAKE_CURRENT_LIST_DIR}/../../../test/host_support")

project(migration_host_test)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/cxx_standard.cmake)
