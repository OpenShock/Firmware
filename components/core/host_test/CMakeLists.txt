cmake_minimum_required(VERSION 3.16)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

# main compiles the core sources under test directly, so no firmware component needs to be registered.
set(COMPONENTS main)

# No mocks: the suite runs on ESP-IDF's real FreeRTOS POSIX port, esp-tls and mbedTLS, over the host's loopback
# interface. Plus the shared host-test stand-ins (Logging.h, openshock_board.h, CONFIG_OPENSHOCK_*).
list(APPEND EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/../../../test/host_support")

project(core_host_test)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/cxx_standard.cmake)
