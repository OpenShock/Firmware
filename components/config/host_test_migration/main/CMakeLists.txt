# The 1.x -> 2.x config migration against flash that loses power, fails or rots at any point: the whole config store as
# the firmware assembles it, over ESP-IDF's real NVS and the real littlefs reader, on one emulated flash. Unlike
# ../host_test, which fakes the 1.x file and fails chosen calls, nothing between the store and the flash is faked here,
# and flash.cpp cuts the power inside any single write or erase.
set(_components ../../..)
set(_shared ../../host_test/main)
idf_component_register(
  SRCS         "test_main.cpp"
               "flash.cpp"            # the --wrap'ed flash: power cuts, failed operations, the retyped partition
               "hub.cpp"              # a hub on it: 1.x firmware's saves, boots, the migration step
               "test_power_cuts.cpp"
               "test_reupgrade.cpp"
               "test_damage.cpp"
               "${_shared}/config_values.cpp"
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
               # What they use
               "${_components}/fs/src/LfsPartition.cpp"
               "${_components}/littlefs/src/lfs.c"
               "${_components}/littlefs/src/lfs_util.c"
               "${_components}/migration/src/TableAttempts.cpp"
               "${_components}/partition_layout/src/PartitionTable.cpp"
               "${_components}/osjson/src/Json.cpp"
               "${_components}/common/src/Convert.cpp"
               "${_components}/common/src/SimpleMutex.cpp"
               "${_components}/common/src/StringHelpers.cpp"
  INCLUDE_DIRS "."
               "${_shared}"                                    # config_values.h, legacy_fixtures.h
               "${_components}/config/include"
               "${_components}/device_control/include"
               "${_components}/core/include"
               "${_components}/captive_portal/include"
               "${_components}/serial_console/include"
               "${_components}/fs/include"
               "${_components}/littlefs/include"
               "${_components}/migration/src"                  # TableAttempts.h
               "${_components}/partition_layout/include"
               "${_components}/crypto/include"
               "${_components}/chipset/include"
               "${_components}/common/include"
               "${_components}/osjson/include"
               "${_components}/serialization/include"
               "${_components}/flatbuffers/flatbuffers/include"
  REQUIRES     unity
               host_support
               freertos
               esp_partition
               nvs_flash
               esp_system
               mbedtls
               esp_event
               esp_wifi
               esp_hal_gpio
               espressif__jsmn
               espressif__json_generator
  WHOLE_ARCHIVE
)

# flash.cpp
foreach(_function
    esp_partition_find_first esp_partition_write esp_partition_write_raw esp_partition_erase_range esp_restart vTaskDelay)
  target_link_options(${COMPONENT_LIB} INTERFACE "LINKER:--wrap=${_function}")
endforeach()

target_compile_definitions(${COMPONENT_LIB} PRIVATE LFS_NO_DEBUG LFS_NO_WARN LFS_NO_ERROR LFS_NO_ASSERT)

# See components/crypto/host_test/main/CMakeLists.txt: esp_mem.o is otherwise not pulled in by the link order.
target_link_libraries(${COMPONENT_LIB} INTERFACE "-u esp_mbedtls_mem_calloc" "-u esp_mbedtls_mem_free")

# Same as the config component itself.
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-error)
