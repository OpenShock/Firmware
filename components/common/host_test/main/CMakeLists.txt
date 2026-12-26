# Compile common's PURE sources directly; Logging.h and the generated
# openshock_board.h that OpenShock.h includes come from test/host_support, which
# also supplies the real CONFIG_OPENSHOCK_* Kconfig values. Absorbed the former
# `util` host test after util was merged into common.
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
               "test_tinyvec.cpp"
               "test_fnproxy.cpp"
               "test_functionref.cpp"
               "test_ratelimiter.cpp"
               "test_backoff.cpp"
               "test_retiredlist.cpp"
               "test_managedtask.cpp"
               "test_hostnameutils.cpp"
               "test_chipset.cpp"             # pin rules on the test board's chip
               "test_chipset_s2.cpp"          # compile-time checks of the pin tables of other chips
               "test_chipset_c3.cpp"
               "fakes.cpp"                    # clock, mutexes and tasks behind the mocks
               "../../src/StringHelpers.cpp"  # StringSplit/StringIContains/FormatToString (out-of-line)
               "../../src/Convert.cpp"
               "../../src/SemVer.cpp"
               "../../src/RateLimiter.cpp"
               "../../src/SimpleMutex.cpp"
  INCLUDE_DIRS "."
               "../../include"  # common's headers (enums/*, Convert.h, SemVer.h, util/*.h)
               "../../../chipset/include"   # Chipset.h (chipset has no suite of its own)
               "../../../temporal/include"  # Temporal.h (esp_timer_get_time)
  REQUIRES     unity
               host_support     # Logging.h, openshock_board.h (test/host_support)
               freertos         # tools/mocks/freertos
               esp_timer        # tools/mocks/esp_timer
               esp_hal_gpio     # Convert.h -> hal/gpio_types.h (moved out of `hal` in IDF 6.0)
  WHOLE_ARCHIVE  # keep the auto-registered TEST_CASEs from being stripped
)
