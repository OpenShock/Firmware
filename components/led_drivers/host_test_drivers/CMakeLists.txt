cmake_minimum_required(VERSION 3.16)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

# Only build 'main'; it compiles the sources under test directly.
set(COMPONENTS main)

# No freertos mock: ESP-IDF's real FreeRTOS POSIX port runs the real SimpleMutexes and tasks. Plus the shared host-test
# stand-ins (Logging.h, openshock_board.h, CONFIG_OPENSHOCK_*).
list(APPEND EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/../../../test/host_support")

project(led_drivers_drivers_host_test)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/cxx_standard.cmake)
