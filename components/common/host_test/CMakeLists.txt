cmake_minimum_required(VERSION 3.16)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

# Only build 'main'; the common headers are pulled in by include path (they are
# header-only, so no firmware component needs to be linked).
set(COMPONENTS main)

# linux-target freertos and esp_timer mocks (fakes.cpp gives them behaviour), and the
# shared host-test stand-ins (Logging.h, openshock_board.h, CONFIG_OPENSHOCK_*).
list(APPEND EXTRA_COMPONENT_DIRS
     "$ENV{IDF_PATH}/tools/mocks/freertos/"
     "$ENV{IDF_PATH}/tools/mocks/esp_timer/"
     "${CMAKE_CURRENT_LIST_DIR}/../../../test/host_support")

project(common_host_test)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/cxx_standard.cmake)
