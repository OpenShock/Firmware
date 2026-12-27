# The config framework (components/config) and every module's config section, compiled directly (not via their
# components, whose logging dependency pulls in app_update, which has no linux port). So the tests drive the store
# as the firmware assembles it: Config::Init, the modules' accessors, jsonconfig, rawconfig and factory reset, under
# the real SimpleMutexes, against ESP-IDF's real NVS over the linux flash emulation and the partition table in
# ../partitions_test.csv. Only the 1.x littlefs reader is faked: stubs/fs/LfsPartition.h is an in-memory file store
# the tests seed with the config file a 1.x hub leaves behind. osjson's Json.cpp and the common sources needed are
# compiled in as well (jsmn / json_generator come from idf_component.yml).
set(_components ../../..)
idf_component_register(
  SRCS         "test_main.cpp"
               "config_values.cpp"    # the config as one value; also compiled by ../../host_test_migration
               "config_test_helpers.cpp"
               "test_roundtrip.cpp"   # API + jsonconfig + rawconfig round trips through the NVS store
               "test_defaults.cpp"    # empty store / missing namespaces / missing keys
               "test_legacy.cpp"      # the 1.x config file (legacy_fixtures.h) imported on first boot
               "test_corrupt.cpp"     # truncated / garbage / tampered input
               "test_storage.cpp"     # store selection, the move from the shared nvs into cfg, the registry
               "test_estop_latch.cpp" # the E-Stop latch, and saved pins that are no longer offered
               "test_migration.cpp"   # the way from the 1.x file into cfg with every step failing
               "faults.cpp"           # the --wrap'ed ESP-IDF calls those tests fail
               "test_wifi_config.cpp" # core's wifi section: import validation, unreadable keys
               "test_gateway_backend.cpp"  # the backend config changing while core's gateway manager uses it
               # The framework
               "${_components}/config/src/Migration.cpp"
               "${_components}/config/src/Nvs.cpp"
               "${_components}/config/src/Parse.cpp"
               "${_components}/config/src/Section.cpp"
               "${_components}/config/src/Store.cpp"
               "${_components}/config/src/Wire.cpp"
               # Each module's section
               "${_components}/device_control/src/radio/RFConfig.cpp"
               "${_components}/device_control/src/estop/EStopConfig.cpp"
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
               "${_components}/partition_layout/src/PartitionTable.cpp"
               "${_components}/osjson/src/Json.cpp"
               "${_components}/common/src/Convert.cpp"        # Json.cpp strict string->int; credential keys
               "${_components}/common/src/SimpleMutex.cpp"    # the section and store locks
               "${_components}/common/src/StringHelpers.cpp"
  INCLUDE_DIRS "."
               "stubs"                                         # fs/LfsPartition.h (in-memory), and what GatewayClient.h and Temporal.h include
               "${_components}/config/include"                 # config/*.h
               "${_components}/device_control/include"         # radio/RFConfig.h, estop/EStopConfig.h
               "${_components}/core/include"                   # wifi/WiFiConfig.h, BackendConfig.h, OtaUpdateConfig.h
               "${_components}/core/src"                       # GatewayClient.h
               "${_components}/http/include"                   # http/HTTPRequestManager.h
               "${_components}/events/include"                 # events/Events.h
               "${_components}/temporal/include"               # Temporal.h
               "${_components}/captive_portal/include"         # captiveportal/CaptivePortalConfig.h
               "${_components}/serial_console/include"         # serial_console/SerialInputConfig.h
               "${_components}/partition_layout/include"       # partition_layout/*.h
               "${_components}/crypto/include"                 # Hashing.h
               "${_components}/chipset/include"                # Chipset.h
               "${_components}/common/include"                 # OpenShock.h, SimpleMutex.h, TinyVec.h, enums/*, util/HexUtils.h
               "${_components}/osjson/include"                 # json/Json.h
               "${_components}/serialization/include"          # serialization/_fbs/HubConfig_generated.h, VerifiedRoot.h
               "${_components}/flatbuffers/flatbuffers/include"
  REQUIRES     unity
               host_support                              # Logging.h, openshock_board.h, ESP32 GPIO caps (test/host_support)
               freertos                                  # SimpleMutex (real POSIX port)
               esp_partition                             # the partition table (linux flash emulation)
               nvs_flash                                 # the store itself
               esp_system                                # esp_restart
               mbedtls                                   # Hashing.h -> mbedtls/md.h
               esp_event                                 # Events.h
               esp_wifi                                  # WiFiCredentials.h -> esp_wifi_types.h (tools/mocks/esp_wifi)
               esp_hal_gpio                              # hal/gpio_types.h (gpio_num_t)
               espressif__jsmn
               espressif__json_generator
  WHOLE_ARCHIVE  # keep the auto-registered TEST_CASEs (and the sections' registry entries) from being stripped
)

# faults.cpp
foreach(_function
    esp_partition_find_first esp_partition_erase_range esp_partition_read
    nvs_flash_init_partition nvs_open_from_partition nvs_set_u8 nvs_set_blob nvs_set_str nvs_get_str nvs_get_blob
    esp_restart)
  target_link_options(${COMPONENT_LIB} INTERFACE "LINKER:--wrap=${_function}")
endforeach()

# See components/crypto/host_test/main/CMakeLists.txt: esp_mem.o is otherwise not pulled in by the link order.
target_link_libraries(${COMPONENT_LIB} INTERFACE "-u esp_mbedtls_mem_calloc" "-u esp_mbedtls_mem_free")

# Same as the config component itself.
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-error)
