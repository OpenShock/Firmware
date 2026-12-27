# The ota component's sources against ESP-IDF's real NVS and partitions (linux flash emulation) and the real config
# store and www parser. What has no linux port, or would need a network, is faked in fakes.cpp: otadata and the
# bootloader's choice of slot, the HTTP client, the gateway and the portal.
set(_components ../../..)
idf_component_register(
  SRCS         "test_main.cpp"
               "fakes.cpp"
               "test_boot_plan.cpp"
               "test_gzip.cpp"
               "test_update.cpp"
               "test_update_schedule.cpp"
               "../../src/GzipInflater.cpp"
               "../../src/OtaUpdateManager.cpp"
               "../../src/PartitionUtils.cpp"
               "${_components}/www/src/WwwImage.cpp"
               "${_components}/www/src/WwwPartition.cpp"
               "${_components}/config/src/Nvs.cpp"
               "${_components}/config/src/Parse.cpp"
               "${_components}/config/src/Section.cpp"
               "${_components}/config/src/Store.cpp"
               "${_components}/core/src/OtaUpdateConfig.cpp"
               "${_components}/osjson/src/Json.cpp"
               "${_components}/common/src/Convert.cpp"
               "${_components}/common/src/SemVer.cpp"
               "${_components}/common/src/SimpleMutex.cpp"
               "${_components}/common/src/StringHelpers.cpp"
  INCLUDE_DIRS "."
               "stubs"                                 # esp_image_format.h, esp_ota_ops.h, esp_timer.h
               "../../include"
               "../../src"
               "${_components}/www/include"
               "${_components}/config/include"
               "${_components}/core/include"
               "${_components}/captive_portal/include"
               "${_components}/crypto/include"
               "${_components}/http/include"
               "${_components}/common/include"
               "${_components}/osjson/include"
               "${_components}/temporal/include"
               "${_components}/serialization/include"
               "${_components}/flatbuffers/flatbuffers/include"
  REQUIRES     unity
               host_support                            # Logging.h, openshock_board.h (test/host_support)
               freertos
               esp_event
               esp_partition
               esp_netif esp_wifi                      # headers only (tools/mocks)
               esp_hal_gpio                            # hal/gpio_types.h, for config/Parse.h
               esp_hw_support                          # esp_random.h
               heap
               mbedtls                                 # Hashing.h
               nvs_flash
               spi_flash                               # esp_partition_mmap
               espressif__jsmn
               espressif__json_generator
               espressif__zlib
  WHOLE_ARCHIVE  # keep the auto-registered TEST_CASEs (and the config section's registry entry) from being stripped
)

# See components/crypto/host_test/main/CMakeLists.txt: esp_mem.o is otherwise not pulled in by the link order.
target_link_libraries(${COMPONENT_LIB} INTERFACE "-u esp_mbedtls_mem_calloc" "-u esp_mbedtls_mem_free")

# Config::HasUsableStore() answers what the test wants (fakes.cpp)
target_link_options(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=_ZN9OpenShock6Config14HasUsableStoreEv")

# Same as the ota component itself.
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-error)
