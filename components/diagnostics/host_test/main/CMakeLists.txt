# Diagnostics without its hardware: the retained log ring, the upload schedule and the SD card layout (format,
# classification, ring head recovery, record packing, dump slots) as pure logic, and the capture and upload path
# (Diagnostics.cpp, Upload.cpp, Uploader.cpp, Coredump.cpp) against the real config store, with the HTTP client, the
# coredump partition and the clock faked (stubs/, fakes.cpp). test_sdlayout.cpp also writes the golden card image that
# tools/sdlog's tests read (see test_golden_image).
set(_components ../../..)
idf_component_register(
  SRCS         "test_main.cpp"
               "fakes.cpp"
               "test_retained_ring.cpp"
               "test_sdlayout.cpp"
               "test_coredump.cpp"
               "test_upload_schedule.cpp"
               "test_upload.cpp"
               "../../src/Coredump.cpp"
               "../../src/Diagnostics.cpp"
               "../../src/DiagnosticsConfig.cpp"
               "../../src/RetainedRing.cpp"
               "../../src/Upload.cpp"
               "../../src/Uploader.cpp"
               "../../src/sdcard/SdLayout.cpp"
               # The config store the opt-ins live in, and the backend section (domain and token)
               "${_components}/config/src/Nvs.cpp"
               "${_components}/config/src/Parse.cpp"
               "${_components}/config/src/Section.cpp"
               "${_components}/config/src/Store.cpp"
               "${_components}/core/src/BackendConfig.cpp"
               "${_components}/osjson/src/Json.cpp"
               "${_components}/common/src/Convert.cpp"
               "${_components}/common/src/SimpleMutex.cpp"
               "${_components}/common/src/StringHelpers.cpp"
  INCLUDE_DIRS "."
               "stubs"                                  # http/HTTPRequestManager.h, LogTap.h, Temporal.h, esp_*.h
               "../../src"                              # Internal.h, RetainedRing.h, sdcard/*
               "../../include"                          # diagnostics/*.h
               "${_components}/common/include"          # Checksum.h, SimpleMutex.h, util/*
               "${_components}/config/include"          # config/*.h
               "${_components}/core/include"            # BackendConfig.h
               "${_components}/osjson/include"          # json/Json.h
  REQUIRES     unity
               host_support                 # Logging.h, openshock_board.h (test/host_support)
               freertos                     # real POSIX port
               esp_partition                # linux flash emulation
               nvs_flash
               esp_hal_gpio                 # Convert.h -> hal/gpio_types.h
               espressif__jsmn
               espressif__json_generator
  WHOLE_ARCHIVE  # keep the auto-registered TEST_CASEs (and the sections' registry entries) from being stripped
)

# Same as the config component itself.
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-error)

# Tasks that delete themselves are parked instead (fakes.cpp), and Unity doesn't fsync() its output (test_main.cpp).
target_link_options(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=vTaskDelete" "-Wl,--wrap=unity_flush")
