# The parts of core that run without WiFi, the gateway or tasks, compiled directly.
set(_components ../../..)
idf_component_register(
  SRCS         "test_main.cpp"
               "test_wifi_policy.cpp"
               "test_gateway.cpp"        # link codes, hub info
               "test_command_list.cpp"
               "test_ws_local.cpp"
               "../../src/message_handlers/ShockerCommandList.cpp"
               "../../src/serialization/JsonAPI.cpp"
               "../../src/serialization/WSLocal.cpp"
               "../../src/wifi/WiFiNetwork.cpp"
               "../../src/wifi/WiFiPolicy.cpp"
               "${_components}/osjson/src/Json.cpp"
               "${_components}/common/src/Convert.cpp"
               "${_components}/common/src/StringHelpers.cpp"
  INCLUDE_DIRS "."
               "../../include"
               "../../src"                                # LinkCode.h, message_handlers/ShockerCommandList.h
               "${_components}/device_control/include"    # CommandHandler.h (faked in test_command_list.cpp)
               "${_components}/config/include"            # config/Wire.h (faked in test_ws_local.cpp)
               "${_components}/chipset/include"
               "${_components}/common/include"
               "${_components}/osjson/include"
               "${_components}/serialization/include"
               "${_components}/flatbuffers/flatbuffers/include"
  REQUIRES     unity
               host_support                               # Logging.h, openshock_board.h, ESP32 GPIO caps (test/host_support)
               esp_wifi                                   # esp_wifi_types.h (tools/mocks/esp_wifi)
               esp_hal_gpio                               # hal/gpio_types.h
               espressif__jsmn
               espressif__json_generator
  WHOLE_ARCHIVE  # keep the auto-registered TEST_CASEs from being stripped
)

# Same as the core component itself.
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-error)
