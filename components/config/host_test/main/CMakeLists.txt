# The config framework (components/config) and every module's config section, compiled directly (not via their
# components, whose logging dependency pulls in app_update, which has no linux port). So the tests drive the store
# as the firmware assembles it: Config::Init, the modules' accessors, jsonconfig and factory reset, under
# the real SimpleMutexes, against ESP-IDF's real NVS over the linux flash emulation and the partition table in
# ../partitions_test.csv. osjson's Json.cpp and the common sources needed are compiled in as well (jsmn /
# json_generator come from idf_component.yml).
set(_components ../../..)
idf_component_register(
  SRCS         "test_main.cpp"
               "config_test_helpers.cpp"
               "test_roundtrip.cpp"   # API + jsonconfig round trips through the NVS store
               "test_defaults.cpp"    # empty store / missing namespaces / missing keys
               "test_corrupt.cpp"     # malformed blobs and JSON
               "test_storage.cpp"     # the store is cfg, the registry, mistyped keys
               "test_faults.cpp"      # an unusable cfg, failed reads / writes / erases, a config left in the shared nvs
               "flash.cpp"            # the --wrap'ed flash: power cuts and failed operations
               "test_power_cuts.cpp"  # the power goes, or a write fails, at every flash operation
               "test_gateway_backend.cpp"  # the backend config changing while core's gateway manager uses it
               # The framework
               "${_components}/config/src/Nvs.cpp"
               "${_components}/config/src/Parse.cpp"
               "${_components}/config/src/Section.cpp"
               "${_components}/config/src/Store.cpp"
               # Each module's section
               "${_components}/device_control/src/radio/RFConfig.cpp"
               "${_components}/device_control/src/estop/EStopConfig.cpp"
               "${_components}/device_control/src/visual/LedConfig.cpp"
               "${_components}/core/src/wifi/WiFiConfig.cpp"
               "${_components}/core/src/wifi/WiFiCredentials.cpp"
               "${_components}/core/src/BackendConfig.cpp"
               "${_components}/core/src/OtaUpdateConfig.cpp"
               "${_components}/captive_portal/src/captiveportal/CaptivePortalConfig.cpp"
               "${_components}/serial_console/src/SerialInputConfig.cpp"
               # The backend config's user, with the HTTP client and the websocket faked (test_gateway_backend.cpp)
               "${_components}/core/src/AppHooks.cpp"
               "${_components}/core/src/GatewayConnectionManager.cpp"
               "${_components}/core/src/http/JsonAPI.cpp"
               "${_components}/core/src/serialization/JsonAPI.cpp"
               # What they use
               "${_components}/osjson/src/Json.cpp"
               "${_components}/common/src/Convert.cpp"        # Json.cpp strict string->int; credential keys
               "${_components}/common/src/SimpleMutex.cpp"    # the section and store locks
               "${_components}/common/src/StringHelpers.cpp"
  INCLUDE_DIRS "."
               "stubs"                                         # esp_timer.h, esp_transport.h, esp_websocket_client.h
               "${_components}/config/include"                 # config/*.h
               "${_components}/device_control/include"         # radio/RFConfig.h, estop/EStopConfig.h, visual/LedConfig.h
               "${_components}/core/include"                   # wifi/WiFiConfig.h, BackendConfig.h, OtaUpdateConfig.h
               "${_components}/core/src"                       # GatewayClient.h
               "${_components}/http/include"                   # http/*.h
               "${_components}/events/include"                 # events/Events.h
               "${_components}/temporal/include"               # Temporal.h
               "${_components}/serialization/include"          # serialization/_fbs/*
               "${_components}/flatbuffers/flatbuffers/include"
               "${_components}/captive_portal/include"         # captiveportal/CaptivePortalConfig.h
               "${_components}/serial_console/include"         # serial_console/SerialInputConfig.h
               "${_components}/chipset/include"                # Chipset.h
               "${_components}/common/include"                 # OpenShock.h, SimpleMutex.h, enums/*, util/HexUtils.h
               "${_components}/osjson/include"                 # json/Json.h
  REQUIRES     unity
               host_support                              # Logging.h, openshock_board.h, ESP32 GPIO caps (test/host_support)
               freertos                                  # SimpleMutex (real POSIX port)
               esp_partition                             # the partition table (linux flash emulation)
               nvs_flash                                 # the store itself
               esp_event                                 # Events.h
               esp_system                                # esp_restart, shutdown handlers
               esp_wifi                                  # WiFiCredentials.h -> esp_wifi_types.h (tools/mocks/esp_wifi)
               esp_hal_gpio                              # hal/gpio_types.h (gpio_num_t)
               espressif__jsmn
               espressif__json_generator
  WHOLE_ARCHIVE  # keep the auto-registered TEST_CASEs (and the sections' registry entries) from being stripped
)

# NVS calls the tests can make fail (NvsFaults in config_test_helpers.h). The call sites are in other object files than
# the definitions, which is what --wrap needs.
target_link_options(${COMPONENT_LIB} INTERFACE
  "-Wl,--wrap=nvs_flash_init_partition"
  "-Wl,--wrap=nvs_flash_erase_partition"
  "-Wl,--wrap=nvs_open_from_partition"
  "-Wl,--wrap=nvs_set_str"
  "-Wl,--wrap=nvs_erase_key"
  # flash.cpp
  "-Wl,--wrap=esp_partition_write"
  "-Wl,--wrap=esp_partition_write_raw"
  "-Wl,--wrap=esp_partition_erase_range"
)

# Same as the config component itself.
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-error)
