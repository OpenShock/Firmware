# The update task's decisions (src/UpdatePolicy.h), and the entry point for update requests in OtaUpdateManager.cpp.
#
# The rest of OtaUpdateManager.cpp needs app_update and the network. It is compiled, but nothing here reaches it, so the
# linker drops it along with its references (--gc-sections) and it needs no fakes.
set(_components ../../..)
idf_component_register(
  SRCS         "test_main.cpp"
               "test_update_policy.cpp"
               "test_update_request.cpp"
               "../../src/OtaUpdateManager.cpp"
               "${_components}/common/src/Convert.cpp"
               "${_components}/common/src/SemVer.cpp"
               "${_components}/common/src/SimpleMutex.cpp"
               "${_components}/common/src/StringHelpers.cpp"
  INCLUDE_DIRS "."
               "stubs"                                 # esp_ota_ops.h, esp_timer.h
               "../../include"
               "../../src"                             # UpdatePolicy.h
               "${_components}/captive_portal/include"
               "${_components}/common/include"         # enums/OtaUpdateStep.h, util/FunctionRef.h
               "${_components}/config/include"
               "${_components}/core/include"
               "${_components}/crypto/include"
               "${_components}/device_control/include"
               "${_components}/flatbuffers/flatbuffers/include"
               "${_components}/fs/include"
               "${_components}/http/include"
               "${_components}/hwutil/include"
               "${_components}/osjson/include"
               "${_components}/serialization/include"
               "${_components}/temporal/include"
               "${_components}/www/include"
  REQUIRES     unity
               host_support
               freertos
               esp_event
               esp_hal_gpio                            # hal/gpio_types.h
               esp_hw_support                          # esp_random.h
               esp_netif esp_wifi                      # headers only (tools/mocks)
               esp_partition
               mbedtls                                 # Hashing.h
               nvs_flash
               espressif__jsmn                         # json/Json.h
               espressif__json_generator
  WHOLE_ARCHIVE  # keep the auto-registered TEST_CASEs from being stripped
)

target_link_options(${COMPONENT_LIB} INTERFACE "LINKER:--gc-sections")

# See components/crypto/host_test/main/CMakeLists.txt: esp_mem.o is otherwise not pulled in by the link order.
target_link_libraries(${COMPONENT_LIB} INTERFACE "-u esp_mbedtls_mem_calloc" "-u esp_mbedtls_mem_free")

# Same as the ota component itself.
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-error)
