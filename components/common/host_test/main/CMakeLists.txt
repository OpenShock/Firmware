# Compile common's sources (and chipset's board checks) directly; Logging.h and the generated
# openshock_board.h that OpenShock.h includes come from test/host_support, which
# also supplies the real CONFIG_OPENSHOCK_* Kconfig values. Absorbed the former
# `util` host test after util was merged into common.
#
# FreeRTOS and esp_timer are CMock mocks backed by host_fakes.cpp: a fake clock, and tasks
# that run as coroutines, so the concurrency helpers are tested deterministically.
idf_component_register(
  SRCS         "test_main.cpp"
               "test_enums.cpp"
               "test_stringhelpers.cpp"
               "test_stringutils.cpp"
               "test_convert.cpp"
               "test_hexutils.cpp"
               "test_ipv4utils.cpp"
               "test_semver.cpp"
               "test_checksum.cpp"
               "test_boarddescriptor.cpp"
               "test_fnproxy.cpp"
               "test_functionref.cpp"
               "test_backoff_hostname.cpp"
               "test_ratelimiter.cpp"
               "test_managedtask.cpp"
               "test_chipset.cpp"
               "host_fakes.cpp"
               "../../src/StringHelpers.cpp"  # StringSplit/StringIContains/FormatToString (out-of-line)
               "../../src/Convert.cpp"
               "../../src/SemVer.cpp"
               "../../src/RateLimiter.cpp"
               "../../src/SimpleMutex.cpp"
               "../../src/TaskUtils.cpp"
               "../../../chipset/src/BoardChecks.cpp"
  INCLUDE_DIRS "."
               "../../include"  # common's headers (enums/*, Convert.h, SemVer.h, util/*.h)
               "../../../chipset/include"   # Chipset.h
               "../../../temporal/include"  # Temporal.h (esp_timer_get_time)
  REQUIRES     unity
               host_support     # Logging.h, openshock_board.h (test/host_support)
               esp_hal_gpio     # Convert.h -> hal/gpio_types.h (moved out of `hal` in IDF 6.0)
               freertos         # tools/mocks/freertos
               esp_timer        # tools/mocks/esp_timer
               esp_system       # esp_task_wdt.h (TaskUtils.cpp), whose functions host_fakes.cpp supplies
  WHOLE_ARCHIVE  # keep the auto-registered TEST_CASEs from being stripped
)

set(_host_support "${CMAKE_CURRENT_LIST_DIR}/../../../../test/host_support/include")
idf_build_get_property(_idf_path IDF_PATH)
idf_build_get_property(_config_dir CONFIG_DIR)

# Chipset.h's reserved-pin table is picked by the preprocessor, one chip per build. Compile its checks once
# for each chip we build for, against that chip's real soc_caps.h and gpio_num.h. Object files only, never linked.
foreach(_chip IN ITEMS esp32 esp32s2 esp32s3 esp32c3)
  add_library(chip_tables_${_chip} OBJECT "chip_tables.cpp")
  target_compile_definitions(chip_tables_${_chip} PRIVATE "OPENSHOCK_TEST_${_chip}")
  target_compile_options(chip_tables_${_chip} PRIVATE "-std=gnu++23")  # cmake/cxx_standard.cmake covers components only
  target_include_directories(chip_tables_${_chip} PRIVATE
    "${_idf_path}/components/soc/${_chip}/include"
    "${_idf_path}/components/esp_hal_gpio/${_chip}/include"
    "${_idf_path}/components/esp_hal_gpio/include"
    "${_idf_path}/components/esp_common/include"
    "${_config_dir}"
    "${_host_support}"
    "../../include"
    "../../../chipset/include")
  add_dependencies(${COMPONENT_LIB} chip_tables_${_chip})
endforeach()

# host_support's Logging.h must refuse a log call whose format does not match, as the firmware's does.
function(check_log_call name call expect_compiles)
  file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/${name}.cpp" "#include \"Logging.h\"\nvoid f() { ${call}; }\n")
  set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)  # Compile only, there is no main()
  try_compile(_compiles "${CMAKE_CURRENT_BINARY_DIR}/${name}" "${CMAKE_CURRENT_BINARY_DIR}/${name}.cpp"
    CMAKE_FLAGS "-DINCLUDE_DIRECTORIES=${_host_support}\\;${_config_dir}"
    COMPILE_DEFINITIONS "-Werror=format"
    OUTPUT_VARIABLE _output)
  set(_result ${_compiles})
  unset(_compiles CACHE)  # Try again on every configure: the header may have changed
  if(NOT _result STREQUAL expect_compiles)
    message(FATAL_ERROR "Logging.h: expected compiles=${expect_compiles} for ${call}\n${_output}")
  endif()
endfunction()
check_log_call(log_call_ok "OS_LOGI(\"T\", \"%d\", 1)" TRUE)
check_log_call(log_call_mismatch "OS_LOGI(\"T\", \"%s\", 1)" FALSE)
