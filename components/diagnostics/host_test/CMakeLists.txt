cmake_minimum_required(VERSION 3.16)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

# Only build 'main'; it compiles the diagnostics sources, and the config framework they read the opt-ins from, directly.
set(COMPONENTS main)

# No freertos mock: uploads run on a real task (ESP-IDF's FreeRTOS POSIX port), so the tests can erase or opt out while
# one is in flight, and the real nvs_flash holds the config.
list(APPEND EXTRA_COMPONENT_DIRS
     "${CMAKE_CURRENT_LIST_DIR}/../../../test/host_support")

project(diagnostics_host_test)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/cxx_standard.cmake)
