cmake_minimum_required(VERSION 3.16)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

# main compiles the client's sources directly, so no firmware component needs to be registered.
set(COMPONENTS main)

# The real FreeRTOS POSIX port (the rate limiter's mutexes), and the shared host-test stand-ins.
list(APPEND EXTRA_COMPONENT_DIRS
     "${CMAKE_CURRENT_LIST_DIR}/../../../test/host_support")

project(http_host_test)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/cxx_standard.cmake)
